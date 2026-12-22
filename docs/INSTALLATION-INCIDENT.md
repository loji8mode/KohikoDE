# Graphical input loss after installing 0.23.0

## What happened

The Arch installer caused an unsupported partial upgrade. Its dependency command upgraded only `xorg-server`. The new X server required XInput ABI **26.0**. The installed Xorg libinput module used **24.4**. The default loader rejects a different ABI major. This prevents Xorg from using the module that handles both the keyboard and the pointer, while the display can continue to draw.

The two Xorg package versions were a warning sign. The direct evidence for the incompatibility comes from the server and driver binaries. The failed session's own Xorg log was unavailable, so the exact loader message on this host remains unobserved.

## Timeline

Times are local to the affected host on 2026-12-18 (UTC+02). The package events come from `/var/log/pacman.log`.

| Time | Evidence |
| --- | --- |
| 00:11:56 | A separate arch-auto-update command ran a pacman sync database refresh (`-Sy`). Its configuration uses the default database path. |
| 00:15:05 | The logged command matched the complete 0.23.0 installer target list, including `xorg-server`. It used `-S --needed --noconfirm`, with no full system upgrade. |
| 00:15:06 | The only ALPM package change was `xorg-server` from `21.1.26-1` to `26.1.0-1`. Common files remained at `21.1.26-1`, the Xorg driver at `1.5.0-1` and libinput at `1.33.0-1`. |
| After reboot | The user reported a moving clock and no keyboard or mouse at graphical login on both Zen and LTS. Keyboard input worked in the boot menu and before X started. |
| 00:35:31–33 | The user restored only the previous server from cache. The user confirmed working keyboard and mouse after `startx`, with no changes to KohikoDE files. |

The installer did not refresh the database itself. It submitted installed packages as explicit sync targets against an already refreshed database. [Pacman's manual](https://pacman.archlinux.page/pacman.8.html) explains that `--needed` skips targets that are already up to date. A target with a newer candidate is eligible for upgrade. The separate refresh followed by a targeted install is a [partial upgrade unsupported by Arch](https://wiki.archlinux.org/title/System_maintenance#Partial_upgrades_are_unsupported). An unattended confirmation removed the opportunity to review the change.

## Why dependency resolution succeeded

Both cached server packages provide `X-ABI-XINPUT_VERSION=24.4` in `.PKGINFO`. The newer one depends on `xorg-server-common` and `xf86-input-libinput` without requiring matching releases. The installed driver declares conflicts with XInput versions below 24 and at or above 25. The advertised 24.4 satisfied these checks even though the new executable used 26.0.

The installed `xf86-input-libinput` package owns both `libinput_drv.so` and the `40-libinput.conf` keyboard and pointer rules. The cached common package contains documentation, licensing and XKB directory scaffolding. It carries neither the loader nor the input module. Matching the common package alone would leave the incompatible driver in place. This investigation makes no claim that a full upgrade at that moment would have supplied a working driver.

## Binary evidence

Static inspection of cached Arch x86-64 packages yielded the following values. No cached executable was run or installed.

| Package | ABI field in payload | XInput ABI |
| --- | --- | --- |
| xorg-server 21.1.26-1 | `LoaderGetABIVersion`, XInput entry `0x180004` | 24.4 |
| xorg-server 26.1.0-1 | `LoaderGetABIVersion`, XInput entry `0x1a0000` | 26.0 |
| xf86-input-libinput 1.5.0-1 | `libinputModuleData` version record, `0x180004` | 24.4 |
| xf86-input-libinput 1.5.0-2 | Same field in a separately cached rebuild, `0x1a0000` | 26.0 |

The installed module's SHA-256 matched the cached 1.5.0-1 payload. The recovered server log shows 24.4 for both sides, followed by successful libinput device assignment. Both retained user Xorg logs were from the older server. No failed-session ABI diagnostic was available in the accessible journal. A [separate Arch report](https://bbs.archlinux.org/viewtopic.php?pid=2316756) documents Xorg rejecting a 24.4 libinput module against major 26. That report corroborates the mechanism on another system.

### Recheck the evidence offline

Use copies of the named packages if available. These commands extract ordinary files into a scratch directory and inspect ELF data. They do not invoke the server, load the module, contact a mirror or write to pacman's database.

```bash
cache=/var/cache/pacman/pkg
scratch=$(mktemp -d)
for v in 21.1.26 26.1.0; do
    pkg="$cache/xorg-server-$v-1-x86_64.pkg.tar.zst"
    bsdtar -xOf "$pkg" .PKGINFO | grep -E 'XINPUT|xorg-server-common|xf86-input-libinput'
    bsdtar -xOf "$pkg" usr/lib/Xorg > "$scratch/server-$v"
    strings -tx "$scratch/server-$v" | grep 'X.Org XInput driver'
    objdump -d --disassemble=LoaderGetABIVersion "$scratch/server-$v"
done
for rel in 1 2; do
    pkg="$cache/xf86-input-libinput-1.5.0-$rel-x86_64.pkg.tar.zst"
    bsdtar -xOf "$pkg" .PKGINFO | grep XINPUT
    bsdtar -xOf "$pkg" usr/lib/xorg/modules/input/libinput_drv.so > "$scratch/driver-$rel"
    strings -tx "$scratch/driver-$rel" | grep 'X.Org XInput driver'
    nm -D "$scratch/driver-$rel" | grep libinputModuleData
    objdump -s -j .data "$scratch/driver-$rel"
done
sha256sum "$scratch"/driver-* /usr/lib/xorg/modules/input/libinput_drv.so
```

For these server builds the XInput string addresses are `0x218a8d` and `0x21a9dc`. In the disassembly the corresponding pointer is stored at frame offset `-0x60` and its version at `-0x58`. In the two modules follow the first pointer from `libinputModuleData` to the version record. The XInput string pointer is at record offset 32 and the little-endian version at offset 40. The upper 16 bits encode the major. The lower 16 bits encode the minor. These offsets describe the inspected builds only.

## Correction in 0.23.1

- The installer never requests an Arch transaction. This applies to fresh installs, missing packages and repeat installs. No refresh, automatic system upgrade, downgrade, package exclusion, dependency override or Xorg ABI override is used.
- `scripts/install-arch.sh --check` examines the installed database with `pacman -T`, `-Q`, `-Dk` and `-Qk`. It verifies tools and pkg-config modules. The default path performs the same checks before building or using sudo. The only privileged operation is `make install`.
- The helper conservatively stops on mismatched server/common package versions. It separately rejects the observed 26.1-series server with driver 1.5.0-1 and the inverse 21.1-series server with 1.5.0-2. These checks cover the identified transition. They cannot certify arbitrary future packages, custom builds or physical input. Passing checks on a newer pair does not imply that release has been tested on hardware.
- Missing optional screenshot or Bluetooth helpers produce guidance. The installer skips Bluetooth user changes if its agent prerequisites are absent.
- Review missing dependencies separately with the system administrator during planned **full-system** Arch maintenance. Check the distribution's current advisories, transaction and recovery access. Verify input on a disposable target before deploying. There is no reason to change a working system to apply this source correction.
- The audit covered the build and run scripts, session wrapper, uninstaller, Make and CMake install paths and documentation. No second package transaction was found. The uninstaller leaves shared packages alone. Standalone build/install targets do not run the Arch preflight.

See [TESTING.md](../TESTING.md) for the isolated regression procedure. The recovery above records the incident. It is not an installation instruction.
