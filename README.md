# KohikoDE Unified

**Current version: 0.23.1**

KohikoDE is an X11 desktop for Arch Linux with a single BSP window manager and two placement modes. It includes a panel, XEmbed tray, launcher, notepad, lock screen, clipboard keeper and native Settings, Audio, Network and Bluetooth apps.

## Choose a mode

Open **Kohiko Settings → General → Window management mode**, click the value to cycle between **Rules** and **Adaptive**, then click **Save**. Run `kohikoctl mode` to read the active mode. A mode change takes effect on the running WM. Open windows stay where they are.

| Mode | What happens when a window opens |
| --- | --- |
| Rules | Applies explicit window rules, startup destinations, session and parent information. Otherwise uses the current workspace and normal layout. Manual moves never train the model. |
| Adaptive | Uses the same decisions first. Can fill an undecided workspace or tiled axis from previous manual moves of that application. Manual moves never edit explicit rules. |

For example, save these lines in `~/.config/kohiko/kohiko.conf` and run `kohikoctl reload` to enable Adaptive while pinning a particular type of window.

```ini
general.window_management_mode=Adaptive
windowrule=app:zen role:PictureInPicture mode:floating horizontal:right vertical:bottom
```

The shipped bindings include Super+D for the launcher, Super+Space to float or tile, Super+F for fullscreen, Super+Shift+W for the rule chooser and Super+Shift+C for reload. Older profiles keep their own bindings. Use `kohikoctl dispatch choose_window` if the chooser has no shortcut.

## Build and stage on Arch

Use a C++20 compiler, Make and pkgconf. The core needs libx11, libxft, fontconfig, imlib2 and PAM. Install libxrandr and libxss for output management and idle detection. D-Bus, libpipewire and librsvg enable all six device app and tray targets. The clipboard keeper uses libXfixes when available. Use a working X11 installation, fonts, NetworkManager, BlueZ and PipeWire with a session manager for hardware integration.

```sh
make -j3 all
./kohiko --version
stage=$(mktemp -d)
make DESTDIR="$stage" install
find "$stage" -type f | sort
```

A complete build includes 11 binaries plus the session script. Check the staged bin directory because missing optional packages can omit native apps. CMake is also supported with `cmake -S . -B build-cmake -G Ninja` and `cmake --build build-cmake -j3`. Use separate Make and CMake build directories. See [testing](TESTING.md) before trying a session.

## Install and start

**Do not run the 0.23.0 Arch installer.** It could upgrade Xorg in isolation. See the [input failure investigation](docs/INSTALLATION-INCIDENT.md). A working desktop needs no reinstall for this correction.

### Arch preflight

Run `scripts/install-arch.sh --check` as a normal user. It only queries local dependencies. It does not build, request elevation, refresh repositories or change packages, profiles or services. If a check fails, review the reported packages separately during planned full-system Arch maintenance. Avoid partial upgrades. Confirm keyboard and pointer operation on a test system before deploying.

The helper checks for a full desktop build and a standard Arch Xorg/libinput session. It needs the following installed packages plus sudo and nproc.

```text
gcc make pkgconf libx11 imlib2 libxft fontconfig pam libxrandr libxss
dbus libpipewire pipewire librsvg ttf-dejavu
xorg-server xorg-server-common xf86-input-libinput libinput
```

Flameshot is optional for the default screenshot shortcut. The optional Bluetooth user setup needs bluez, bluez-tools, bt-agent and systemctl. For a smaller build or a different input stack, review the build targets separately. The standalone Make and CMake targets do not run the Arch checks.

### Deployment

Stage first. The install uses the existing Kohiko names and paths, including absolute XDG autostart, X session, pixmap and service paths. A different CMake prefix alone cannot isolate them. Use a disposable Arch system or a separate test installation. Keep the prior build, a copy of every existing file the stage would replace, and a copy of the config and data directories. Record which staged paths were previously absent. Use your package manager for package-owned files.

On that target choose one installation method.

- **Arch helper** — Run `scripts/install-arch.sh` as the login user. It repeats the local checks, builds and runs `sudo make install`. It creates missing config and `~/.xinitrc` files. With the Bluetooth prerequisites present, it attempts to enable the user pairing service and suppress the competing Blueman autostart for that user. The helper never installs dependencies.
- **Manual** — Run `sudo make install` from the verified build. For a fresh user, seed the config once as that user with the commands below.

```sh
mkdir -p "$HOME/.config/kohiko"
cp -n /usr/local/share/kohiko/default.conf "$HOME/.config/kohiko/kohiko.conf"
```

Review the sample workspace launches, terminal, browser, wallpaper and shortcuts first. The sample launches Zen, Discord, Telegram, Steam and Flameshot. Select **Kohiko** at X11 login or use `exec /usr/local/bin/kohiko-session` as the final command of a dedicated startx session. Never launch a second WM on a running desktop. The wrapper supervises crashes and exits normally on `kohikoctl quit`. The optional user Bluetooth agent unit is installed without being enabled by Make. See [device integration](docs/AUDIO_NETWORK_BLUETOOTH.md).

## Upgrade and rollback

- Both original main profiles use `~/.config/kohiko/kohiko.conf`. You can also set `KOHIKO_CONFIG_PATH` for the session or pass an explicit filename to `kohiko`. Set `KOHIKO_STATE_DIR` to use a candidate data directory. Pick one profile at a time. Separate candidates are never merged automatically.
- Startup adds missing schema values after a backup. It keeps existing values, comments, repeated lines and unknown directives. The active new setting wins. Without it, a true legacy `general.adaptive_placement` selects Adaptive. Missing, false or unrecognised values select Rules. A profile with no identifying flag cannot be distinguished from Rules. Choose Adaptive explicitly in that case. An absent file stays absent until a Settings save. Use the sample for default shortcuts.
- Before migration the current file is copied to `kohiko.conf.bak`. Earlier snapshots are retained with numbered suffixes. A failed backup stops migration. Native app preferences under the XDG config directory remain separate. The WM uses `$XDG_DATA_HOME/kohiko` or `~/.local/share/kohiko` for state by default. Adaptive reads `placement_habits` and backs up headerless records as `placement_habits.v1.bak` before conversion. Rules leaves this file alone.
- To undo a mode change, select the other mode and save. To undo a migration, exit the session first. Inspect the snapshots and restore the intended file. `kohikoctl restore-config` overwrites the current config with the latest .bak. A unified restart migrates missing settings again.
- For a full rollback, log out, restore the previous installation from its package or recorded file backup, remove only newly introduced paths from the staging manifest and restore the matching config and state snapshots. **The original Rules release deletes Adaptive history on startup.** Preserve a separate copy before booting it. Do not rely on uninstall to recover overwritten files.

See the [feature guide](docs/USER_GUIDE.md), [clipboard guide](docs/CLIPBOARD_KEEPER.md), [architecture](ARCHITECTURE.md), [roadmap](ROADMAP.md), [test record](TESTING.md) and [changelog](CHANGELOG.md). The original MIT license and attribution are in [LICENSE](LICENSE).
