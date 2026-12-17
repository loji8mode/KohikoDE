# Kohiko

Kohiko is a lightweight Linux desktop environment for X11, built around
its own X11 tiling window manager. That window manager follows a
Hyprland-style BSP (binary space partitioning) layout: every new window
splits the space next to whatever's focused, `Super+LMB` drags pick a
window up and swap it with wherever you drop it, and `Super+RMB` drags
resize a window and everything next to it adjusts automatically. Around
it, Kohiko integrates the rest of a small, native desktop session: a bar,
a launcher (`Super+D`), a scratch notepad (`Super+N`), a lock screen, and
session/power handling, all part of the same `kohiko` process, plus
standalone native audio/network/Bluetooth apps (see
[Audio, network, and Bluetooth](#audio-network-and-bluetooth)). Every
piece is drawn the same plain-Xlib way, with no Qt, GTK, or compositor
dependency anywhere in the stack.

**Current version: 0.23.0** - the *Kohiko Rules* line: where a window opens
is decided by the layout and by the [Window rules](#window-rules) you write
explicitly; nothing is ever learned from where you put windows. See
[CHANGELOG.md](CHANGELOG.md) for what changed in each release and the
known limitations of the current one.

Kohiko is **not** a Hyprland replacement and it isn't Wayland - Hyprland is
a Wayland compositor, which means competing with it feature-for-feature
would mean writing a compositor, a renderer, and an input stack from
scratch. Kohiko instead borrows the parts of Hyprland's tiling *behaviour*
that make it pleasant to use (the BSP dwindle-style layout, `hyprctl`-style
IPC, sane defaults) and implements them as a plain X11 window manager, on
top of decades-old, extremely well understood APIs. The payoff: no
compositing, no GPU shaders, no decorative effects, nothing running that
doesn't have to - just gaps, borders, and tiling, plus the one animation
rule the project does follow: motion only ever plays to confirm an action
you just took (a swapped window sliding into its new tile), never as
decoration. It should run comfortably on hardware that would struggle with
a full compositor.

## Contents

- [Building](#building)
- [Running it](#running-it)
- [kohiko-session](#kohiko-session)
- [Automatic login (optional)](#automatic-login-optional)
- [Configuration](#configuration)
- [Kohiko Settings](#kohiko-settings)
- [Configuration migration & recovery mode](#configuration-migration--recovery-mode)
- [Window rules](#window-rules)
- [Multi-monitor](#multi-monitor)
- [Wallpaper](#wallpaper)
- [Autostart](#autostart)
- [Keyboard layouts / languages](#keyboard-layouts--languages)
- [Default keybindings](#default-keybindings)
- [System tray](#system-tray)
- [Audio, network, and Bluetooth](#audio-network-and-bluetooth)
- [EWMH support](#ewmh-support)
- [The mouse: swap, move, and resize](#the-mouse-swap-move-and-resize)
- [The launcher (Super+D)](#the-launcher-superd)
- [The notepad (Super+N)](#the-notepad-supern)
- [The power menu](#the-power-menu)
- [Native lock screen](#native-lock-screen)
- [Suspend integration](#suspend-integration)
- [Display sleep](#display-sleep)
- [Fonts and languages](#fonts-and-languages)
- [kohikoctl / IPC](#kohikoctl--ipc)
- [Architecture](#architecture)
- [Done](#done)
- [Planned](#planned)
- [Intentionally unsupported](#intentionally-unsupported)

See also: [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) - a fuller
architecture reference covering the whole project (core WM, the
shared UI toolkit behind `kohiko-settings`/`kohiko-audio`/
`kohiko-network`/`kohiko-bluetooth`, IPC, configuration, and the
rendering pipeline), kept up to date as the project evolves rather
than describing one point in time.

## Building

You need a C++20 compiler and the X11 development headers, plus Imlib2
(icon loading and rendering for the launcher/notepad, and the lock
screen's optional background/logo images - icon-theme *lookup* is
Kohiko's own freedesktop Icon Theme Specification implementation, see
`include/IconResolver.h`, so no toolkit dependency is needed for that),
Xft/fontconfig (text rendering - see
[Fonts and languages](#fonts-and-languages)), and libpam (the lock
screen's authentication - see [Native lock screen](#native-lock-screen)).
There's no Qt, GTK, or compositor dependency of any kind, and no toolkit
is used for the bar/launcher/notepad/lock screen's own UI - just plain
Xlib shapes plus Xft text.

```sh
sudo apt install build-essential libx11-dev libimlib2-dev \
                  libxft-dev libfontconfig-dev libpam0g-dev fonts-dejavu-core
# optional, for multi-monitor geometry:
sudo apt install libxrandr-dev
# optional, for idle-timeout locking and the X11 fallback half of
# display-sleep inhibition (see Display sleep):
sudo apt install libxss-dev
# optional, for the primary (D-Bus) half of display-sleep inhibition:
sudo apt install libdbus-1-dev
# optional, for kohiko-audio/kohiko-network/kohiko-bluetooth and their
# tray widgets (see Audio, network, and Bluetooth) - all three
# required together for those six binaries to build at all (the third,
# librsvg2-dev, is what SvgRenderer.cpp renders .svg/.svgz icons
# through - see include/SvgRenderer.h); everything else in this
# repository builds fine without them:
sudo apt install libdbus-1-dev libpipewire-0.3-dev librsvg2-dev
```

Also install the lock screen's PAM service file - without it, every
password is rejected (or, on some distros, PAM's own fallback silently
takes over instead - see [Native lock screen](#native-lock-screen) for
exactly what happens and why installing this matters either way):

```sh
sudo cp pam/kohiko /etc/pam.d/kohiko
```

Two build systems are provided; pick whichever you'd rather have installed.

**Plain `make`** (no cmake required):

```sh
make -j$(nproc)          # -> ./kohiko, ./kohikoctl, ./kohiko-settings, ./kohiko-choose-window, and (if libdbus-1-dev
                           #    + libpipewire-0.3-dev are present) ./kohiko-audio, ./kohiko-network,
                           #    ./kohiko-bluetooth, and their three tray widgets
make test                 # unit tests (BSP tree, window rules + their config store, autostart plan,
                           # session persistence, config migration, recovery mode, DBusValue, ...; no
                           # X server needed) plus live end-to-end tests of the real `kohiko` under
                           # Xvfb (window rules, autostart, session restore, XEmbed, tray redraw -
                           # each skips gracefully if Xvfb isn't installed)
make test-monitors        # MonitorManager/XRandr tests (needs a real X server - skips gracefully without one)
sudo make install          # installs to /usr/local, incl. every app's .desktop entry + icon,
                           # the tray widgets' autostart entries under /etc/xdg/autostart, and
                           # kohiko-session + the xsessions entry that points to it (see below)
```

**CMake:**

```sh
scripts/build.sh           # -> build/kohiko, build/kohikoctl, build/kohiko-settings, and
                           #    (same conditions as above) build/kohiko-audio, build/kohiko-network,
                           #    build/kohiko-bluetooth, and their tray widgets
```

`kohiko-settings` (see [Kohiko Settings](#kohiko-settings)) is Kohiko's
own settings GUI - part of this same repository and build, needing
nothing beyond the X11/Xft already listed above, not a separate project
or package.

If `libxrandr-dev` is present, both build systems automatically compile in
XRandr-based monitor detection (`KOHIKO_HAVE_XRANDR`); if it isn't, Kohiko
falls back to treating the whole X display as one monitor, which is
correct for the common single-monitor case regardless. `libxss-dev`
(`KOHIKO_HAVE_XSS`) and `libdbus-1-dev` (`KOHIKO_HAVE_DBUS`) are
detected and compiled in the same way, independently of each other and
of XRandr - see [Native lock screen](#native-lock-screen) and
[Display sleep](#display-sleep) for exactly what's disabled (gracefully -
never a build failure) without each one.

### Arch Linux: one-command install

```sh
scripts/install-arch.sh
```

Installs every pacman dependency Kohiko needs (`base-devel`, `libx11`,
`libxrandr`, `imlib2`, `libxft`, `ttf-dejavu`, `xorg-server`, `libxss`,
`dbus`, `pipewire`, `librsvg`, `flameshot`, `bluez`, `bluez-tools` - see
the script's own comments for exactly what each one is for), builds
with `make -j$(nproc)`, runs `sudo make install` (which registers Kohiko
as a session - see [Running it](#running-it) below - the same as on any
other distro; nothing here is Arch-specific about that part anymore),
drops a default config in `~/.config/kohiko` if you don't have one yet,
and sets up a `~/.xinitrc` that starts it - but only if you don't
already have one, so it never overwrites an existing setup. Run it as
your normal user; it calls `sudo` itself for the steps that need it.

It also finishes the Bluetooth setup automatically (see
[Audio, network, and Bluetooth](#audio-network-and-bluetooth) for why
any of this is necessary at all): a `~/.config/autostart/blueman.desktop`
override that suppresses `blueman-applet`'s own tray icon/notifications
without touching the system copy Blueman's own package owns (so a
`pacman -Syu` upgrade of `blueman` can't undo it), and
`systemctl --user enable --now kohiko-bt-agent.service` to start the
headless pairing agent `kohiko-bluetooth` needs. Both are idempotent -
running the installer again (an upgrade, say) won't duplicate or
clobber either, and neither step ever touches a file it didn't create
itself (a customized `~/.config/autostart/blueman.desktop` of your own
is left alone, with a message telling you so).

`scripts/uninstall-arch.sh` is the reverse: disables
`kohiko-bt-agent.service`, removes the `blueman.desktop` override
(restoring `blueman-applet`'s normal autostart) *only* if it's still
exactly what `install-arch.sh` itself created, and runs
`sudo make uninstall` to remove every system-wide file `sudo make install`
put in place. It never removes `bluez`/`bluez-tools` themselves (general
system Bluetooth infrastructure, not something Kohiko owns) or your own
`~/.config/kohiko/kohiko.conf`/`~/.xinitrc`.

## Running it

Kohiko installs as a normal, selectable X11 session, the same way any
other window manager or desktop environment does: `sudo make install`
(or the CMake equivalent) registers an `xsessions` entry, so "Kohiko"
just shows up in your display manager's session list (SDDM/GDM/LightDM/
...) - pick it at login like any other session, no extra setup needed.
That entry launches `kohiko-session`, a small wrapper that's the actual
session entry point (`Display Manager -> kohiko-session -> kohiko`) -
see [kohiko-session](#kohiko-session) below for exactly what it adds on
top of running `kohiko` directly: mainly, restarting it with backoff if
it ever crashes, rather than the whole session just ending.

Without a display manager, add the same thing to `~/.xinitrc` yourself
(`scripts/install-arch.sh` already does this for you, if you don't have
one yet):

```sh
# ~/.xinitrc
exec kohiko-session
```

For quick testing, iterating on a config change, or anything else where
you specifically don't want crash-restart behavior, run `kohiko` itself
directly instead - both are always installed side by side:

```sh
kohiko                       # or ./kohiko / ./build/kohiko before installing
```

To try Kohiko out **without** touching your real session at all, run it
nested inside a nested X server:

```sh
scripts/run-xephyr.sh 1     # opens a 1600x900 window running Kohiko on :1
```

On first run Kohiko looks for `~/.config/kohiko/kohiko.conf`; if it isn't
there yet, copy the shipped defaults to start from:

```sh
mkdir -p ~/.config/kohiko
cp config/default.conf ~/.config/kohiko/kohiko.conf
```

(You can also pass a config path explicitly: `kohiko /path/to/file.conf` -
`kohiko-session` forwards any arguments it's given straight through to
`kohiko` unchanged.)

## kohiko-session

The actual process a display manager launches (`Display Manager ->
kohiko-session -> kohiko` - see [Running it](#running-it) above), not
`kohiko` itself - a small, deliberately simple POSIX shell script
(`scripts/kohiko-session`) whose whole job is:

- **A clean exit ends the session.** If `kohiko` exits with status 0 -
  a deliberate logout/quit, or the same clean exit its own
  SIGTERM/SIGINT handling already produces - `kohiko-session` doesn't
  restart it; it just exits the same way itself.
- **A crash gets a limited, backed-off restart.** Any other exit
  (non-zero status, or killed by a signal) restarts `kohiko` after a
  short delay that grows on each consecutive failure (1s, 2s, 4s, ...,
  capped at 30s) - up to 5 restarts in a row before giving up
  entirely and letting the session fail, rather than looping forever.
  A crash-free run of at least 30 seconds resets that count back to
  zero, so one crash after hours of normal use still gets the full
  restart budget.
- **SIGTERM/SIGINT end the session, not a "crash".** A display manager
  or `systemd` ending your session normally signals the session leader
  (this script) rather than `kohiko` directly - `kohiko-session`
  forwards that signal to the running `kohiko` and waits for it to
  exit (falling back to `SIGKILL` after 10 seconds if it doesn't),
  then exits cleanly itself, with no restart.

This complements [Recovery mode](#configuration-migration--recovery-mode)
rather than overlapping with it, and the two need no coordination
between them at all: `RecoveryMode` decides what a *given* start of
`kohiko` actually does (fall back to built-in defaults if the previous
attempt never reached "ready"); `kohiko-session` only decides whether
there's a next start at all, and how many times that's allowed to
happen. A config-caused crash loop is exactly the case where both
matter together - `kohiko-session` keeps relaunching `kohiko` (up to
its own limit), and `RecoveryMode` makes the very next one of those
relaunches fall back to safe defaults automatically. Without a wrapper
like this at all, a single crash would simply end the whole session -
`RecoveryMode`'s own safe-defaults logic would never even get a next
launch to run on.

## Automatic login (optional)

The full flow this enables: **boot → display manager auto-logs one
specific user in with no username or password prompt → `kohiko-session`
starts `kohiko` → Kohiko's own [native lock screen](#native-lock-screen)
is shown immediately → enter that user's password once → unlock →
desktop.** Nobody ever types a username anywhere in that flow - display
manager greeters already show existing system users to pick from rather
than asking you to type one, and autologin skips that step entirely for
whichever one you've configured.

This is entirely opt-in and does nothing on its own - Kohiko never
touches your display manager's configuration unless you explicitly ask
it to:

```sh
sudo kohikoctl configure-autologin
```

This detects your active display manager (via the `display-manager`
systemd service, falling back to checking for a known DM binary if
that's not applicable), checks whether autologin is already configured
for it (in which case it stops immediately and leaves that alone - see
below), shows you *exactly* what it's about to create and asks which
user to log in automatically, and only ever makes any change after an
explicit `y` at a confirmation prompt that **defaults to No** - pressing
Enter, or anything other than `y`/`yes`, aborts with nothing changed.

**LightDM and SDDM** are fully supported: configuring writes a single
new drop-in file (`/etc/lightdm/lightdm.conf.d/60-kohiko-autologin.conf`
or `/etc/sddm.conf.d/60-kohiko-autologin.conf`) rather than editing your
existing `lightdm.conf`/`sddm.conf` in place - your original file is
never touched, and removing autologin later is always exactly "delete
that one file":

```sh
sudo kohikoctl configure-autologin --undo
```

**GDM** is detected but not automatically configured - it has no
equivalent drop-in mechanism for this specific setting, only one shared
`custom.conf` file this tool has no business assuming the rest of the
structure of. Add these two lines to its `[daemon]` section by hand
instead (`/etc/gdm/custom.conf` or `/etc/gdm3/custom.conf`, depending on
your distro):

```ini
AutomaticLoginEnable=true
AutomaticLogin=yourusername
```

**Any other or undetected display manager** falls back to this same
manual documentation - `kohikoctl configure-autologin` makes no changes
at all when it can't confidently identify a supported one, printing
exactly why (nothing installed, more than one candidate found with none
clearly active, or a display manager it doesn't have specific support
for).

**If autologin is already configured for your display manager** -
however it was set up, by this tool or otherwise - `kohikoctl
configure-autologin` finds it (checking both the main config file and
any drop-in directory) and refuses outright, printing exactly where it
found it. Kohiko will never modify or overwrite an existing autologin
configuration; remove or edit it by hand first if you want to
reconfigure it.

A few things worth being explicit about:

- This does **not** change the target user's password or disable their
  normal login - it only skips the display manager's own username/
  password prompt. Anyone with physical or console access to the
  machine reaches a Kohiko desktop without entering a password (though
  still has to get past the lock screen above to actually unlock it, if
  `lockscreen.after` is configured to lock at startup - see
  [Native lock screen](#native-lock-screen)). Only set this up on a
  machine you trust physically.
- Kohiko does not implement its own username/user-picker anywhere for
  this - a Kohiko *session* always belongs to exactly one already-
  logged-in OS user (see [Native lock screen](#native-lock-screen)'s own
  notes on how the lock screen resolves its username), the same as any
  other window manager; "picking a user" is inherently the display
  manager's own job, before Kohiko ever starts.
- No plaintext password is ever read, stored, or handled by this
  feature at any point - it only ever writes a *username* to a config
  file display managers already read for exactly this purpose.
  Authentication itself is unaffected: still your normal system
  password, still checked by PAM, exactly as without autologin.

### No display manager? (console + `startx`)

Everything above assumes a display manager (SDDM/GDM/LightDM/...) is
already showing a graphical login screen. If instead you boot to a
plain text console, log in at a `login:` prompt, and type `startx`
yourself, the flow above doesn't apply - there's no display manager
for it to configure. `kohikoctl configure-console-autologin` is the
counterpart for exactly that setup:

```sh
sudo kohikoctl configure-console-autologin
```

The full flow this enables: **boot → a getty automatically logs one
specific user into a shell on one specific virtual console, with no
username or password prompt → that login shell's own profile
automatically runs `startx` → `~/.xinitrc` → `kohiko-session` starts
`kohiko` → Kohiko's own [native lock screen](#native-lock-screen) is
shown immediately → enter that user's password once → unlock →
desktop.** Exactly one password prompt either way - the console login
step is what this removes, not Kohiko's own lock screen.

Same opt-in behaviour as the display-manager version: asks which
account and which console (`tty1` by default) to log into
automatically, shows *exactly* what it's about to create, and only
proceeds after an explicit `y` at a confirmation prompt that
**defaults to No**. The console name must be a plain `tty` followed by
digits (`tty1`, `tty2`, ...) - anything else is rejected immediately,
before any preview is even computed, since that value is written
directly into a filesystem path and file content. (This exists because
someone once typed their password into that prompt by mistake, and
earlier versions accepted it without complaint - see the CHANGELOG's
0.21.1 entry if you're on an older build than that.) It writes two
things:

- A systemd drop-in at `/etc/systemd/system/getty@<tty>.service.d/
  60-kohiko-autologin.conf` (the standard override pattern for adding
  a flag to a template unit - never edits the vendor `getty@.service`
  file itself), passing `agetty --autologin <user>`.
- A small guarded block appended to that user's own login-shell
  profile (`~/.bash_profile`, `~/.zprofile`, or `~/.profile`,
  whichever their actual shell reads - detected from `/etc/passwd`,
  never assumed) that runs `exec startx`, but only when nothing
  already put an X session on that shell (`$DISPLAY` is unset) *and*
  it's genuinely the specific console this was configured for - so
  opening a terminal, SSHing in, or switching to a different virtual
  console never triggers it. `exec` (rather than a plain `startx`)
  means logging out of Kohiko ends that shell too, so the next
  boot-time getty on that console simply repeats the same automatic
  cycle - the console equivalent of a display manager re-showing its
  autologin session after logout.

```sh
sudo kohikoctl configure-console-autologin --undo
```

removes exactly those two things: the getty drop-in file, and exactly
the marked block it added to the profile file (identified by
`# >>> kohiko console-autologin >>>`/`# <<< ... <<<` comment markers) -
every other line already in that profile, before or after it, is left
completely untouched.

A few things worth being explicit about, on top of everything the
display-manager version's own notes above already say (all still
true here: no password is ever read/stored, only a username; normal
login and the account's password are both unaffected; physical/console
access reaches a Kohiko desktop with no password prompt, only mitigated
by the lock screen if `lockscreen.after` is configured to engage at
startup):

- **Only systemd-managed consoles are supported.** A non-systemd init
  falls back to manual documentation, the same graceful "detected but
  not automated" pattern GDM gets in the display-manager version above.
- **Only bash/zsh/a POSIX-ish shell (dash, plain `sh`) are supported**
  for the profile half, detected from the target account's actual login
  shell in `/etc/passwd`. Anything else (fish, csh/tcsh, a custom login
  shell) is refused outright with the one line to add by hand instead
  of guessing at unfamiliar syntax:
  ```sh
  [ -z "$DISPLAY" ] && [ "$(tty)" = "/dev/tty1" ] && exec startx
  ```
- **This assumes `~/.xinitrc` already `exec`s `kohiko-session`, not
  `kohiko` directly** (see [kohiko-session](#kohiko-session) above for
  why that distinction matters - mainly, crash-restart behaviour).
  `configure-console-autologin` checks for this and prints a warning if
  it finds the direct-`kohiko` form, but won't rewrite that file for
  you, since it might have other customization around that line.
- **If your profile already auto-starts X some other way** (a
  hand-written guard predating this feature, for instance), Kohiko
  still sets up the getty autologin - that part is genuinely new either
  way - but skips appending its own block on top, leaving your existing
  setup completely untouched rather than adding a redundant, dead-code
  copy.

## Configuration

The format is deliberately simple: `key=value`, one per line, `#` for
comments. Four kinds of key are allowed to repeat (`bind=`, `exec.<name>=`,
`windowrule=` - see [Window rules](#window-rules) - and `monitor=` - see
[Multi-monitor](#multi-monitor)); every other key is a single setting
where the last occurrence wins. See
[`config/default.conf`](config/default.conf) for the full annotated set -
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
Settings' own Save does automatically). Autostart
(`auto_start_programs=`, `workspace<N>=` and XDG entries) is the one
exception - it only ever runs once per login session, never on reload,
so reloading the config doesn't relaunch every autostart program.

## Configuration migration & recovery mode

Picking up a new Kohiko release never means re-diffing
`config/default.conf` by hand: every startup, Kohiko compares your
`kohiko.conf` against every setting the current build actually knows
about (`ConfigSchema` - the same source of truth Kohiko Settings itself
uses) and appends `key=default` for anything genuinely missing, under
its own clearly marked `# --- Added automatically by Kohiko (config
migration...) ---` section - never touching a key you already have,
active or (deliberately) commented-out, and never "fixing" a key you
explicitly set to an empty value on purpose. A config that's already
fully up to date is left completely untouched, mtime included. A backup
of the file is written to `kohiko.conf.bak` the moment there's actually
something to migrate.

If Kohiko crashes before finishing startup, the *next* launch detects
that automatically (a small marker file records whether the previous
attempt reached a stable running state) and falls back to built-in
defaults instead of retrying the same configuration that most likely
caused it - backing up the suspect file to `kohiko.conf.bak` first (the
same backup migration itself uses) and logging exactly what happened.
Once you've fixed the problem, restore your configuration with:

```sh
kohikoctl restore-config          # or: kohikoctl restore-config /path/to/kohiko.conf
```

This is a plain filesystem operation, not an IPC command - it works
even while Kohiko is still running on the safe-defaults fallback (or
isn't running at all). A broken configuration can never make Kohiko
permanently unusable.

## Window rules

Kohiko decides the default layout. **You** explicitly override it, per
application, with a window rule - and Kohiko never silently learns
anything from where you happen to put windows. Moving, dragging,
resizing, swapping or sending a window to another workspace is always
just that one manual action: it never creates, changes or removes a
rule. A rule exists only because you wrote one - with the dialog below,
in the Settings Window Rules tab, or by hand in `kohiko.conf` - so the
same application with the same saved rule always opens in the same
place.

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
`workspace<N>=` autostart > its transient parent > the current workspace.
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
workspace. Any floating window - automatic or `mode:floating` - opens
sized at whatever it actually asked for (its `WM_NORMAL_HINTS`, or
failing that its own size at the moment it asked to be mapped) rather
than a flat fraction of the screen, so it doesn't get squashed or
stretched into a size it was never designed for. A newly opened
floating window - the rule dialog included - always comes to the top,
and the focused floating window is never left hidden behind another.

### Adaptive placement has been removed

Earlier versions (0.20.x-0.21.x) tried to *learn* a workspace or side
for an application from how often you moved it by hand. That is gone
entirely - it could turn a one-off, temporary move into a permanent
placement, and "why did it open there?" had no answer you could read or
change. Nothing replaces it automatically: use the dialog above (or
Settings > Window Rules) to say what you want, once, explicitly.

On the first start after upgrading Kohiko deletes the old
`$XDG_DATA_HOME/kohiko/placement_habits` file and removes
`general.adaptive_placement` from `kohiko.conf` (the previous config is
saved to `kohiko.conf.bak` first, and both removals are logged). The old
data is deliberately **not** converted into rules - it recorded
accidents as much as intentions.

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
[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md#ui-toolkit-uiwidget--friends))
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
  its own, installed and enabled automatically by
  [`scripts/install-arch.sh`](#arch-linux-one-command-install) as
  `kohiko-bt-agent.service`, a `systemd --user` unit. This
  deliberately isn't `blueman-applet`'s own pairing-agent plugin: that
  plugin is hard-coupled, in Blueman's own source, to Blueman's own
  tray icon plugin, so there's no supported way to get one without the
  other - `install-arch.sh` suppresses `blueman-applet`'s autostart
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
asynchronous. See [docs/AUDIO_NETWORK_BLUETOOTH.md](docs/AUDIO_NETWORK_BLUETOOTH.md#tray-mouse-contract-and-slow-operations)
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
back to `hicolor` - see [docs/AUDIO_NETWORK_BLUETOOTH.md](docs/AUDIO_NETWORK_BLUETOOTH.md#icon-loading)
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

See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) for how these three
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

### Floating windows: stacking

Tiled windows always sit *below* the floating ones: a floating window is
never covered by a tile. Among floating windows the one you raised or
focused most recently is on top, and the order is stable - two
overlapping floating windows do not swap places because of a layout
change or a workspace round trip. A newly opened floating window (the
rule dialog included) comes to the top. `Super`+drag grabs the floating
window that is actually on top. When you carry a tile with `Super`+drag
and drop it with nothing to swap with (its own slot, a gap, a floating
window), it goes back *under* the floating tier instead of staying above
every floating window it overlaps.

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

## Architecture

This section covers the WM core specifically. For how this fits
together with the shared UI toolkit, the companion apps
(`kohiko-settings`/`kohiko-audio`/`kohiko-network`/`kohiko-bluetooth`),
IPC, and configuration as a whole, see
[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

Roughly the file layout the project was designed around, one responsibility each:

| File                       | Responsibility |
|----------------------------|----------------|
| `BSPTree` / `BSPNode` / `BSPLeaf` / `BSPSplit` | The tree itself: placement-aware insert-next-to-focused (natural direction, then the other direction, then shrinking other tiles - never below `general.min_tile_*`), direction-aware remove-and-collapse, swap, resize, rotate, flip, neighbor search, hit-testing, JSON dump |
| `LayoutEngine`             | Walks the tree and turns ratios into pixels (gaps, borders, smart gaps/borders) |
| `WindowManager`            | Coordinator - owns everything else, sequences the actual X11 event handling |
| `KeyboardManager`          | Config binds -> grabbed keys -> `Command`s. No other logic. |
| `MouseManager`             | The Super+drag state machine described above, plus routing ambient pointer motion to monitor-focus-follow when no drag is active |
| `Animator`                 | The small rect-tween stepper behind the Swap-drop animation |
| `Launcher`                 | The native `Super+D` input box |
| `Notepad`                  | The native `Super+N` scratch-notes box, with disk persistence |
| `EventDispatcher`          | One `switch` over every X11 event type |
| `XConnection`              | The only file that calls Xlib directly (almost) |
| `WorkspaceManager` / `Workspace` | Owns every workspace (and its own independent `BSPTree`) for the process lifetime - no notion of a single "current" one; see [Multi-monitor](#multi-monitor) |
| `WindowRepository`         | `WindowID -> ManagedWindow*`, plus the `Focused()/Floating()/Scratchpad()/Visible()` filters |
| `ManagedWindow`            | Everything Kohiko knows about one window |
| `Config` / `ConfigParser`  | The `key=value` file, with repeatable keys for `bind=`/`exec.*=`/`windowrule=`/`monitor=` |
| `WindowRule`                | Parses/matches `windowrule=` lines - see [Window rules](#window-rules) |
| `IPCServer` / `kohikoctl`  | The Unix-socket control protocol and its CLI client |
| `Bar`                      | One instance per monitor - its own workspaces/active-highlight, scratchpad/notepad indicators, clock, transient notifications - plain Xlib text, no toolkit |
| `MonitorManager` / `Monitor` / `MonitorRule` | XRandr detection and hotplug, one monitor's geometry/`WorkArea()`/active workspace, `monitor=` rule parsing - see [Multi-monitor](#multi-monitor) |
| `PowerMenu`                | The bar's `[Power]` popup - exactly Shutdown/Restart/Suspend, see [The power menu](#the-power-menu) |
| `LockScreen` / `Authenticator` | The native lock screen and its PAM authentication (run in a short-lived forked child, never inline in the main process) - see [Native lock screen](#native-lock-screen) |
| `ConfigSchema`             | Metadata about `Config`'s keys (category/group/type/default/description/allowed values) - what Kohiko Settings actually renders from; `Config` itself doesn't reference this at all, see [Kohiko Settings](#kohiko-settings) |
| `ConfigWriter`             | Line-preserving `kohiko.conf` write path - edits existing lines in place rather than regenerating the file; both Kohiko Settings' own Save and `ConfigMigration` (see below) are built on this, see [Kohiko Settings](#kohiko-settings) |
| `ConfigMigration` / `RecoveryMode` | Auto-appends missing `ConfigSchema` keys on startup, and falls back to built-in defaults after a crash before startup finished - see [Configuration migration & recovery mode](#configuration-migration--recovery-mode) |
| `AutologinConfigurator`    | Backs `kohikoctl configure-autologin` - display manager detection, existing-autologin checking, and the drop-in file write/undo itself, kept separate from the interactive confirmation prompt (`tools/kohikoctl.cpp`) - see [Automatic login](#automatic-login-optional) |
| `ImageRenderer`            | Shared Imlib2-based image scaling (fill/fit/center/stretch) into a `Pixmap` - used by both `WallpaperManager` and `LockScreen`'s own background image, see [Wallpaper](#wallpaper) |
| `WallpaperManager`         | Resolves and renders the desktop wallpaper, independently per monitor and per workspace, with live file-change reloading via `inotify` - see [Wallpaper](#wallpaper) |
| `AppDirWatcher`            | `inotify`-based watch on every launcher application directory, feeding `EventLoop`'s `select()` set - see [The launcher](#the-launcher-superd) |
| `SettingsWindow`           | `kohiko-settings` itself - a separate ordinary application, not part of the `kohiko` process, see [Kohiko Settings](#kohiko-settings) |

A `BSPNode`'s `Geometry()` is its raw tree-partition rect (no gaps - used
for hit-testing and neighbor search because it tiles the workspace with no
dead zones); a `ManagedWindow`'s `Geometry()` is the actual on-screen rect
after gaps and border are subtracted. Swapping re-points which window a
leaf refers to rather than touching any rect, which is what makes it safe
to lay out again immediately afterward - `Animator` then plays that
transition back over a couple of frames instead of applying it instantly,
which is the only place Kohiko's "no decorative animation" rule allows
motion at all. The dragged window's animation starts from wherever it
visually was under the cursor at the moment of the drop
(`Rect::ClampedTo()`'d onto the drop monitor's work area since 0.20.4 -
a window carried at a fixed grab-offset from the cursor for the whole
drag can legitimately end up partially off-screen, harmless while
actually dragging, but wrong as an animation's own starting point; see
the 0.20.4 CHANGELOG entry) rather than from its old tile position, so
the transition reads as "it settles where you dropped it," not "it
teleports back, then slides."

Before a window is ever inserted, `BSPTree::Insert()`'s placement-aware
overload (and `HasSpaceForAnotherWindow()`, its non-mutating probe of the
same logic) tries, in order: the anchor's natural split direction; the
*other* split direction (a wide-but-shallow or tall-but-narrow anchor can
easily fit one way and not the other); and finally shrinking other tiles
- nearest to the anchor first, walking outward toward the root - but
never past `general.min_tile_width/height`, or a leaf's own declared
`WM_NORMAL_HINTS` minimum if it's larger. If none of that finds room,
`WindowManager` falls back to another workspace or, failing that,
floating, instead of ever tiling a window into an unusably small space.
The same escalating logic protects tiled windows afterward, too: a
window that keeps sending `ConfigureRequest`s asking for something other
than the tile it was actually given (`general.tiling_misbehavior_threshold`
in a row) gets pulled out of the tree and switched to floating -
`general.tiling_misbehavior_fallback` - rather than being forced back
into a tile it's already shown it won't render into correctly.

Closing a window promotes its sibling straight into the freed slot -
if that sibling is itself a further-split pair rather than a single
window, `BSPTree::Remove()` also re-derives that pair's own split
direction (at any depth) against the area it actually inherits, using
the same wide-slot-splits-vertically/tall-slot-splits-horizontally
rule a fresh `Insert()` already applies. Without this (0.20.4), a pair
that made sense side by side in a short, wide slot stayed side by
side - now unnaturally narrow - once closing an unrelated neighbour
promoted that whole slot to fill a much taller column; see the 0.20.4
CHANGELOG entry for the exact before/after. Ratios are never touched
by this, only direction, so a manually-resized pair keeps its
relative proportions, just applied to whichever axis now applies.

## Done

- **BSP tiling** with `Super+LMB` swap-drag and `Super+RMB` resize-drag,
  rotate/flip, and the misbehaving-client fallback described above.
- **Multi-monitor**: independent per-monitor workspaces, focus-follows-
  mouse per monitor, one bar per monitor, and live hotplug - connecting,
  disconnecting, or reconfiguring a monitor re-detects the whole layout,
  rebuilds bars, and re-homes any floating window left positioned off
  every remaining monitor, without a restart.
- **Adoption of already-mapped windows at startup** - restarting Kohiko
  (or starting it into a session where other windows are already open)
  manages whatever's already there exactly like a window opened normally:
  tiled or floated per the same window rules, skipping only
  override-redirect windows and other panels/docks (`_NET_WM_WINDOW_TYPE_DOCK`).
- **The launcher (`Super+D`) and notepad (`Super+N`)** open centered on
  whichever monitor the cursor is on - falling back to the focused
  monitor, then the primary one, if the cursor is outside every monitor.
- **The scratchpad** reliably keeps real X input focus across workspace
  switches, so releasing it (`Super+Space`) or typing into it keeps
  working no matter how many times you've switched away and back since
  showing it.
- **The notepad**: persisted multi-line text, a stable caret (drawn as
  its own overlay rather than an inline character, so it doesn't reflow
  the line or vanish depending on font), Home/End, and Ctrl+Backspace/
  Ctrl+Delete word deletion.
- **`kohikoctl` / IPC**: `reload`, `workspace <N>`, `movetoworkspace <N>`,
  `launcher`, `notepad`, `scratchpad`, `close`, `focus <left|right|up|down|next|prev>`,
  `move <left|right|up|down>`, `rotate`, `flip`, `focusmonitor`/
  `movetomonitor <left|right|up|down|N>`, `exec`, `choose_window`,
  `quit` - see [kohikoctl / IPC](#kohikoctl--ipc).
- **EWMH support**, the system tray, autostart, per-window rules
  (`windowrule=`), per-monitor rules (`monitor=...,workspace=N`), and
  keyboard layout switching - see their own sections above.
- **Session restore** - every window's workspace, tiled/floating
  state, floating geometry, monitor, fullscreen state, and - for a
  tiled window - its actual position in the BSP layout relative to
  its neighbours are all remembered across a restart and reapplied
  when it comes back up, so the layout you see right after logging
  back in closely resembles what you actually had before logging out.
  Keyed off the window's own X11 ID (stable across a Kohiko-only
  restart), so it applies only to windows that were already open when
  Kohiko started - and only once - because X11 recycles window IDs and a
  brand-new window must never inherit a dead one's state. See
  `session.restore_priority` in `config/default.conf` for how a
  conflicting window rule and saved session are reconciled (default:
  the rule wins). Restoring a tiled window's exact former position is
  necessarily best-effort: if the window it was next to hasn't
  reopened yet this session, it's placed the ordinary way instead,
  same as any other new window. Also covers being stopped via
  `SIGTERM`/`SIGINT` (a session manager restarting it, or a plain
  `pkill kohiko`), not just a clean `kohikoctl quit`.
- **Explicit window rules** (`windowrule=`) - you decide, per
  application, which workspace it opens on, which side of the layout,
  and whether it is tiled, floating or fullscreen, with
  `Super+Shift+W` (`kohiko-choose-window`), the Settings Window Rules
  tab, or by hand. Every aspect is independent and optional, matching
  is by the application's `WM_CLASS` - and, for an application that
  opens different kinds of window (a browser and its Picture-in-Picture
  overlay), by `role:`/`type:` as well, so each kind gets its own rule
  (0.22.1: in the dialog's "Applies to" row and in Settings, not only by
  hand) - and Kohiko never learns any of it from what you do: moving, dragging, resizing or swapping windows
  never creates or changes a rule. (This replaced the "adaptive
  placement" of 0.20.x-0.21.x, which is gone - see
  [Window rules](#window-rules).)
- **A power menu on every bar** - shutdown/restart/suspend, nothing
  else - see [The power menu](#the-power-menu).
- **A native lock screen** - PAM-authenticated, no `i3lock`/
  `betterlockscreen` dependency, configurable clock/date/hostname/
  username display, a `lockscreen.after` setting governing exactly when
  it engages automatically (`never`/`manual`/`suspend`/`always`), and a
  best-effort secure wipe of the typed password from memory right after
  it's used - see [Native lock screen](#native-lock-screen) and
  [Suspend integration](#suspend-integration).
- **Kohiko Settings** (`kohiko-settings`) - a native configuration GUI,
  installed automatically alongside `kohiko`/`kohikoctl` with its own
  `.desktop` entry and icon: a category sidebar, settings grouped under
  sub-headings, search, an (i) info icon per setting (description,
  default, allowed values, recommendation), inline validation, and
  Save/Reset to Default - editing `kohiko.conf`'s existing lines
  in place rather than regenerating the file, so hand-editing the same
  file remains fully supported alongside it. See
  [Kohiko Settings](#kohiko-settings). Every text field - a plain
  setting, or a structured row below - places the caret exactly where
  you click, not just at the start or end.
- **Structured `windowrule=`/`monitor=` editors in Kohiko Settings** -
  each rule is its own row (for a window rule: the application plus
  optional `instance:`/`title:` fields, a `role:` field and a click-to-
  cycle `Type:` button for the window kind, then Workspace and click-to-
  cycle Horizontal/Vertical/Mode buttons that each have an explicit
  Default;
  for a monitor rule an output-name field and a workspace number), with
  its own "+ Add rule" button and a `x` to remove a row - no need to
  remember the underlying syntax by hand, even though what actually
  gets saved to `kohiko.conf` is exactly that same syntax.
- **Idle-timeout locking** - `lockscreen.idle_timeout_minutes` locks
  the screen automatically after that many minutes with no keyboard/
  mouse input anywhere on the display, independent of `lockscreen.
  after`'s own Suspend/startup triggers, and of whether anything is
  actively inhibiting display sleep (see the next item) - watching a
  video keeps the *display* on, but doesn't by itself keep the session
  unlocked forever. 0 (the default) disables it; still fully subject
  to `lockscreen.after=never`.
- **Display-sleep inhibition** - Kohiko provides the standard
  `org.freedesktop.ScreenSaver`/`org.freedesktop.PowerManagement`
  D-Bus `Inhibit`/`UnInhibit` interfaces itself (whenever nothing
  else - a full desktop environment's own session services, say - is
  already providing them), so any application that already knows how
  to ask a desktop not to sleep the screen while it's active - browsers
  playing video (a YouTube tab in Firefox or Chromium), VLC, mpv,
  presentation software - keeps the display awake for exactly as long
  as it says to, whether or not its window happens to be fullscreen.
  If an inhibiting application crashes without releasing its inhibit,
  it's released automatically the moment Kohiko notices that
  application disappear from the bus, so a crash can never wedge the
  display awake indefinitely. A plain X11 check ("is a currently-
  visible window fullscreen") is the fallback for content that isn't
  D-Bus-aware. Never disables DPMS itself, and never delays a genuinely
  idle display from sleeping on schedule - turn off with `general.
  inhibit_sleep_during_playback=false` if you'd rather the display's
  configured timeout applied completely unconditionally.
- **Native audio, network, and Bluetooth apps** (`kohiko-audio`,
  `kohiko-network`, `kohiko-bluetooth` - see
  [Audio, network, and Bluetooth](#audio-network-and-bluetooth)) with
  matching tray widgets, built on PipeWire, NetworkManager, and BlueZ
  respectively - Kohiko still doesn't replace any of those, just adds
  a native UI in front of each.
- **Persistent monitor preferences** - a monitor that isn't pinned by
  an explicit `monitor=` rule remembers whatever workspace it was
  actually showing as of the last clean shutdown and starts back on
  it, rather than resetting to "first available" on every restart -
  see [Configuration migration & recovery mode](#configuration-migration--recovery-mode)'s
  neighbourhood in `SessionStore`.
- **Automatic config migration and recovery mode** - an existing
  `kohiko.conf` is kept in sync with whatever settings the current
  build actually knows about automatically (never touching a key
  that's already there), and a crash before startup finishes falls
  back to built-in defaults on the next launch rather than repeating
  the same failure forever - see
  [Configuration migration & recovery mode](#configuration-migration--recovery-mode).
- **Live launcher refresh** - installing, editing, or removing a
  `.desktop` file anywhere the launcher scans is picked up
  automatically (`inotify`, no polling), no restart or manual
  `kohikoctl reloadlauncher` needed - see
  [The launcher](#the-launcher-superd).
- **Wallpaper**, independently configurable per monitor and per
  workspace, four scale modes, live-reloading on file changes, and
  optionally shared with the native lock screen - see
  [Wallpaper](#wallpaper).
- **A proper installable session**: `kohiko-session` (crash-restart
  supervision with backoff, complementing Recovery mode above rather
  than duplicating it) as the actual session entry point, an
  `xsessions` entry on every install method (not just Arch), the
  native lock screen integrated with `systemd-logind`'s own
  session-lock mechanism (`loginctl lock-session` reaches it; its
  locked state is reported back correctly), and opt-in
  `kohikoctl configure-autologin` for LightDM/SDDM - see
  [kohiko-session](#kohiko-session) and
  [Automatic login](#automatic-login-optional).

## Planned

Nothing currently planned - see [Done](#done) for what shipped most
recently.

## Intentionally unsupported

- **The scratchpad holds one window at a time, by design** - assign a
  new one only after closing (or `Super+Space`-releasing) the current
  occupant. This isn't planned to change; a single scratchpad slot is
  the whole point of it staying simple.
- **The notepad is intentionally minimal** - no undo, no text
  selection, no copy/paste. It's a quick-notes box, not a text editor,
  and won't grow into one.
- **Moving a floating window around isn't bound to anything, by
  design** - it spawns centered and stays wherever the client puts it
  or wherever you leave it via its own controls.
- **`general.tiling_misbehavior_*` only ever detects fighting via
  repeated, conflicting `ConfigureRequest`s** (see `config/default.conf`)
  - the only signal X11 actually gives a window manager for "this
  client isn't happy with the geometry it was given." It can't see
  rendering glitches directly, so a client that visually misrenders
  without ever asking to be resized won't trip it; `windowrule=float`
  (or `=tile`) on that specific application remains the direct fix for
  those.


## Clipboard retention (X11)

This Rules 0.22.1 patch includes `kohiko-clipboard`, a lightweight standalone
X11 clipboard keeper and in-memory history manager. It keeps normal Ctrl+V
working even after the application you copied from has closed. It installs
as an XDG autostart entry and does not change KohikoWM or its input handling.
Use `kohiko-clipboard --history` and `--pick N` for earlier copies. Full build,
installation (including a safe clipboard-only install on *newer* Kohiko),
privacy notes and tests: [docs/CLIPBOARD_KEEPER.md](docs/CLIPBOARD_KEEPER.md).
