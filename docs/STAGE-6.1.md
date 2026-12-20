# Stage 6.1 · Interactive Settings

This release builds on KohikoDE 0.23.6 at 4134e08. Settings uses the existing native X11, Cairo and Xft controls. The configuration stays in the existing profile. Save writes only staged changes and retains unrelated keys. Closing a picker or pressing Escape discards its draft.

## Bar and Input

Bar offers four clock presets and six date presets. The preview formats the current time in the session's locale. Custom accepts strftime values and shows a reference alongside the preview. The previously saved custom value remains in the profile until the user confirms a replacement. The panel uses the same locale as Settings. The height field still writes `general.bar_height` using its existing numeric control.

The keyboard editor reads the XKB rules registry installed on the machine. Layouts and variants use their registry descriptions. Settings displays their configured order and limits the list to the number of groups XKB supports. A blank legacy list continues to follow the X server. For new layout changes, the WM passes separate layout, variant and option arguments to setxkbmap. Unrelated server options are retained. A matching previously active group is restored once X11 reports the new rules. A keymap configured externally remains active until a layout setting is changed or the selected session starts.

Shortcut editing uses the same X11 keysym and mouse-button resolution as the WM. It compares physical keycodes and modifier masks when a shortcut is assigned. Recording grabs the keyboard for the capture dialog, then releases it on completion, cancellation, focus loss or dismissal. The editor never runs the command being assigned. Existing bindings, including command arguments and aliases, stay available in Advanced bindings. Restoring shipped defaults asks for confirmation and keeps additional commands. It skips a default that would take a shortcut already used by a retained binding. The Input page Reset stages layout and mouse defaults. Keyboard shortcuts use their dedicated, confirmed restore action.

## Startup applications

The application picker uses the shared AppIndex and its desktop-entry cache. Entries selected from the catalog are stored by desktop ID. Custom commands are retained as command strings including arguments and environment assignments. Advanced startup commands exposes the older space-separated lists. Those lists keep their behavior and relative launch order if left as written. Editing a simple legacy entry in the application manager moves that entry to the new list and removes its original token in the same save. Shell-style legacy lists remain editable as a whole.

Each `autostart.entry` record stores enabled state, workspace, launch mode, entry kind and target. These records are read on session startup. App entries take precedence over matching legacy or XDG entries. Multiple independently written commands remain expressible. Disconnected or temporarily missing applications retain their entries. Saving startup edits alone leaves the running session's autostart plan alone.

Tray startup is offered for hikoPlayer when its matching desktop entry and dedicated `hikoplayer-mini` executable are available. The real executable was found by read-only inspection. The launch test uses a mock executable. For other applications, the selector explains that there is no verified tray entry point. Apps that support an explicit tray command can use a custom command. No package-managed desktop files are edited.

Minimized startup uses the WM's existing EWMH iconification and the launch process ID. Native desktop entries that support process tracking can report a PID through GIO. An application that activates an existing process, keeps its process outside the launch tree or omits the window PID may open normally. Transient and utility windows stay accessible. Use **Restore minimized startup windows** on the Autostart page to make these windows available again.

## Wallpaper

Wallpaper shows the current filename and preview, offers Fill, Fit, Center and Stretch, and retains the background color picker. The browser includes Home, Pictures, the local filesystem and eligible mounted locations. The path field can open a file directly. A directory listing is asynchronous and capped at 4,096 visible results or 16,000 inspected entries. The path field remains available past the cap. Only the selected image is decoded. Previews use a 480-pixel maximum dimension. The picker keeps up to ten previews and Settings keeps its current preview. Common formats use scaled GdkPixbuf decoding. Less common Imlib2 formats can use the same decoder as the wallpaper renderer in a short-lived helper.

Detected output names come from XRandR when available. Saved disconnected outputs remain selectable. A workspace override still takes precedence over a monitor override. Removing an override affects only the selected workspace or output. The page Reset applies to the default image, mode and color. The existing `path=` directive is kept for ordinary paths. The writer uses `path_hex=` when delimiters or surrounding whitespace would otherwise make a filename ambiguous. When the file disappears or fails to render, the renderer retains the previous background region if a previous render is available. Wallpaper reload while locked refreshes the existing contrast calculation. Authentication and physical lock handling are unchanged.

## Physical review checklist

- Try clock and date presets with the desktop locale and a custom font. Check the centered clock and hover date. Verify the saved bar height.
- Add and reorder real XKB variants. Check a switching shortcut, the panel indicator and normal typing before and after Save. Record and cancel a shortcut with real hardware.
- Check click-to-focus and actual move and resize gestures with edited mouse buttons.
- On a disposable login, verify the real hikoPlayer tray entry point and process-tracked minimize and restore. Check a local application and a Flatpak.
- Pick images on the SSD and a removable local drive. Disconnect the drive, then verify that the previous image and stored override behave as expected.
- Verify overrides across physical outputs, hotplug and workspace changes. Review the lock clock over the resulting wallpaper.
- Review the [Stage 5.2 checklist](STAGE-5.2.md) and [Stage 6 checklist](STAGE-6.md).

The screenshots show private Xvfb sessions with fixture profiles and applications. Physical verification of Stage 5.2, Stage 6 and Stage 6.1 is pending.

## Performance

Measurements use optimized builds on the Ryzen 3 3200G, private 1440×1000 Xvfb screens and seven fresh profiles per version. Latencies end at the corresponding X11 paint. Startup measures from process launch to the first painted Settings window. Search measures from the input event to a change in visible results. The preview measurement includes opening the selected local path and painting its 4K PNG thumbnail.

| Median | 0.23.6 | 0.23.6.1 |
| --- | ---: | ---: |
| Settings first frame, ms | 43.91 | 39.60 |
| Open Input page, ms | 3.77 | 7.93 |
| Settings initial RSS, MiB | 26.93 | 27.33 |
| Settings RSS at the end of its exercised path, MiB | 26.93 | 33.02 |
| WM idle RSS, MiB | 30.68 | 30.83 |
| WM idle CPU, % of one core | 0.00 | 0.00 |
| Open XKB layout picker, ms | — | 17.57 |
| Search layouts and variants, ms | — | 2.21 |
| Open shortcut editor inventory, ms | — | 20.40 |
| Search shortcuts, ms | — | 1.55 |
| Open startup application picker, ms | — | 21.63 |
| Search startup applications, ms | — | 10.23 |
| Open wallpaper browser, ms | — | 19.00 |
| Paint the selected 4K preview, ms | — | 183.32 |

The Input page took about 4.16 ms longer in this fixture, with the first visit building the XKB registry catalog. Initial Settings RSS grew by 0.40 MiB. The end RSS figures use different interaction paths because the baseline has no interactive pickers. The after path opens each new editor and loads an image. The slowest measured 0.23.6.1 Settings startup took 150.13 ms. The two-second WM idle samples have roughly 0.5 percentage points of CPU resolution. A dash marks an interface introduced in 0.23.6.1.

Launcher benchmarks use the repository's existing X11 frame harness. The release evidence includes the seven before and seven after runs for first open, warm open and input, plus the measured medians in the verification log.

## Verification and limitations

The Settings model test covers format conversion, variant positions, option preservation, key aliases, startup record round trips and wallpaper escaping. The X11 Settings test edits the real application and verifies saved state, shortcut grab release, working mouse input and wallpaper resolution. The startup test uses a private app catalog, a fixture tray executable and an ordinary X11 client with a window PID. The installer suite simulates package-manager transactions. Archive extraction and both build-system staging manifests are checked alongside the installed-file hashes.

The graphical startup editor manages Kohiko's entries. Other applications' XDG autostart files remain under their original ownership. Keyboard-layout metadata comes from the installed rules registry and unusual hand-written XKB options are available in Advanced options. The image browser lists local paths and preserves manual path entry for uncommon filenames. Formats that require the fallback decoder cost more to preview. Files larger than 256 MiB or 100 million pixels exceed the preview limit. The established background renderer retains its existing format support.
