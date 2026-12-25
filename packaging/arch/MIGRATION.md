# Migrating from a manual `/usr/local` install to the Arch Linux package

If you previously installed KohikoDE using `sudo make install` or `scripts/install-arch.sh`, files live under `/usr/local` plus four fixed system paths:

- `/usr/share/xsessions/kohiko.desktop`
- `/usr/share/pixmaps/kohiko-{settings,audio,network,bluetooth}.svg`
- `/etc/xdg/autostart/kohiko-{clipboard,audio-tray,network-tray,bluetooth-tray}.desktop`
- `/usr/lib/systemd/user/kohiko-bt-agent.service`

Pacman will refuse to overwrite unmanaged files at those paths (this is a safety feature).

## Safe migration steps

1. **Back up your personal configuration and placement state** (as your normal user):
   ```sh
   mkdir -p ~/kohiko-backup
   cp -a ~/.config/kohiko ~/kohiko-backup/ 2>/dev/null || true
   cp -a ~/.local/share/kohiko ~/kohiko-backup/ 2>/dev/null || true
   ```
2. **Log out** of Kohiko (or run from a TTY) so no running session binaries are removed underneath you.
3. **Remove the old manual installation** from your old source directory:
   ```sh
   sudo make uninstall
   ```
   (Or run `./scripts/uninstall-arch.sh` as your normal user, which also disables `kohiko-bt-agent.service` if present and leaves `~/.config/kohiko` and `~/.xinitrc` untouched.)
   *(Note: do not touch unrelated system packages or Xorg.)*
4. **Install the KohikoDE Arch package**:
   ```sh
   sudo pacman -U ./kohikode-1.1.0-1-x86_64.pkg.tar.zst
   ```
   (Or `sudo pacman -S kohikode` once the signed repository is published.)
5. **Update `~/.xinitrc` if you use `startx`**:
   Change `exec /usr/local/bin/kohiko-session` to:
   ```sh
   exec /usr/bin/kohiko-session
   ```
6. **Wallpaper compatibility**: Existing `wallpaper.default=/usr/local/share/kohiko/wallpapers/...` entries continue to work automatically via KohikoDE 1.0.0+'s built-in fallback to `/usr/share/kohiko/wallpapers/...`. You may optionally update those paths to `/usr/share/kohiko/wallpapers/...` at your convenience.
7. **Re-enable the optional Bluetooth pairing agent** if you used it:
   ```sh
   systemctl --user enable --now kohiko-bt-agent.service
   ```
8. Log back into **Kohiko**. Your Rules/Adaptive mode, rules, `window_preferences`, and `placement_habits` remain intact.

## Avoiding partial Arch upgrades

When installing dependencies on Arch Linux, never run `pacman -Sy <pkg>` in isolation. Perform full coherent upgrades (`pacman -Syu`) separately as part of normal Arch system maintenance. See [`docs/INSTALLATION-INCIDENT.md`](../../docs/INSTALLATION-INCIDENT.md) for why.
