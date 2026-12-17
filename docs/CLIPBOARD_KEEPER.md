# Kohiko Clipboard Keeper (Rules 0.22.1 addition)

Kohiko now includes a separate X11 clipboard manager called `kohiko-clipboard`.
This fixes the common X11 problem where copying text from a program and then
closing that program causes Ctrl+V in other applications to paste nothing.

The manager is a small user-session process; it **does not alter** KohikoWM,
window focus, workspace management, the cursor, mouse/keyboard input, or PRIMARY
(middle-click) selection. It handles the normal `CLIPBOARD` selection.

## Behavior

- When an application claims `CLIPBOARD`, the manager immediately requests and
  retains its advertised common formats, then serves the retained copy if the
  original application exits. Supports `UTF8_STRING`, `STRING`, common plain
  text, `text/uri-list`, the GNOME copied-files format, and common image MIME
  types such as `image/png` and `image/jpeg`.
- Implements `TARGETS`, `TIMESTAMP`, `CLIPBOARD_MANAGER`/`SAVE_TARGETS`, and
  incoming/outgoing X11 `INCR` transfers for larger clipboard payloads.
- Keeps **up to 20 clipboard entries, at most 64 MiB total, in RAM**. Each
  individual advertised target is limited to 24 MiB. Clipboard history is
  **not written to disk**, so it is erased after logout, a reboot, or a
  `--clear`. This avoids silently leaving sensitive copied data on disk.
- Only the clipboard owner exiting is required to trigger retention; the
  window manager can continue running unchanged.
- Uses XFixes selection-owner notifications if libXfixes is available at
  runtime. Otherwise, it polls the owner every 75 ms. An application that
  terminates immediately before it has answered *any* clipboard conversion
  request cannot be recovered reliably by any asynchronous keeper.
- Respects another clipboard manager owning `CLIPBOARD_MANAGER`; does not
  compete for ownership or override it.

## Building

From the project root:

```sh
make kohiko-clipboard
make clipboard-test  # needs Xvfb and xvfb-run
```

With CMake, the `kohiko-clipboard` target is built independently of the
existing WM executable; `ctest -R ClipboardKeeperLive` runs the isolated
clipboard test when Xvfb is installed.

## Install only the clipboard component (recommended if running newer Kohiko)

This archive is based on **Rules 0.22.1**. If you are currently running a newer
KohikoWM release (e.g. 0.23.x), **do not run `sudo make install`** from this
old archive: that would overwrite your newer WM binary.

Instead, install only the clipboard manager and its XDG autostart entry:

```sh
make kohiko-clipboard
sudo install -Dm755 kohiko-clipboard /usr/local/bin/kohiko-clipboard
sudo install -Dm644 desktop/kohiko-clipboard.desktop /etc/xdg/autostart/kohiko-clipboard.desktop
```

Kohiko's standard XDG autostart starts it on the next login. In your *current*
session, start it manually once as the normal user (not root):

```sh
nohup /usr/local/bin/kohiko-clipboard --daemon \
  >"${XDG_RUNTIME_DIR}/kohiko-clipboard.log" 2>&1 </dev/null &
```

If another manager already owns the clipboard-manager selection, Kohiko's
keeper exits without taking over. Do not run two clipboard managers at once.

## History commands

```sh
kohiko-clipboard --status   # Is it running? How many items?
kohiko-clipboard --history  # Show numbered items (0 = newest)
kohiko-clipboard --pick 2   # Restore item 2 as the active clipboard
kohiko-clipboard --clear    # Erase memory history and any owned CLIPBOARD
```

History is intentionally command-line-only in this initial implementation:
no popup/history keyboard shortcut was added. Normal Ctrl+C and Ctrl+V work
without using these commands.

## Verification

Run `make clipboard-test` or use the test commands above and confirm:

1. Copy text from a running app.
2. Close that app completely.
3. Paste into a different app with Ctrl+V.
4. Check `kohiko-clipboard --history` and restore an older copy with `--pick`.

The included Xvfb regression test checks UTF-8 text, clipboard-owner exit,
history restore/clear, 150 KB X11 INCR transfer, and preservation of a binary
`image/png` MIME payload. These are controlled X11 tests; they are not a
substitute for testing with your specific editor/browser.

## Known limitations

- Not a persistence service across logouts. Only in-session clipboard history.
- Does not preserve every arbitrary vendor-specific MIME format; it captures
  the common formats listed above.
- It stores copied file **references**, not file contents. Deleting a file
  makes a preserved URI unusable.
- The desktop clipboard and X11 selection protocol are not a privacy/security
  boundary; other X11 clients with access to the same display may read it.
- If you use a different clipboard manager, leave it in charge instead of
  simultaneously running this one.
