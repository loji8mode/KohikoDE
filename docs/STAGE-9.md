# Stage 9 · KohikoDE 1.0.0 stable release and distribution

KohikoDE Unified **1.0.0** promotes the physically accepted **0.23.8.3** desktop (`04fbe12`) to the first stable release. No new desktop features or architectural changes were introduced; the existing C++20 X11 architecture, Rules and Adaptive placement modes, visual identity, and configuration compatibility are preserved.

## Changes in 1.0.0

- **Version consistency:** Bumped `include/Version.h` to `1.0.0` and updated `CMakeLists.txt`, `README.md`, `CHANGELOG.md`, `ROADMAP.md`, and `TESTING.md`.
- **Native packaging prefix support:** Parameterized `Makefile` (`PREFIX ?= /usr/local`, `LIBEXECDIR ?= $(PREFIX)/libexec/kohiko`) and `CMakeLists.txt` (`KOHIKO_LIBEXECDIR`, prefix-substituted `default.conf` and `kohiko.desktop`). Default `/usr/local` installs stay byte-identical; Arch Linux `/usr` packaging installs cleanly without `/usr/local` artifacts.
- **License installation:** Both Make and CMake install `LICENSE` (MIT) and `third_party/lucide/LICENSE` (ISC / Feather MIT) under `<prefix>/share/licenses/kohikode/`. Added `THIRD_PARTY_NOTICES.md`.
- **Session opener bridge discovery:** `scripts/kohiko-session` checks `../lib/kohiko/xdg-open` before falling back to `../libexec/kohiko/xdg-open`, supporting both `/usr/lib/kohiko` and `/usr/local/libexec/kohiko`.
- **Seamless wallpaper migration:** `WallpaperManager::ResolveFor()` falls back between `/usr/local/share/kohiko/wallpapers/` and `/usr/share/kohiko/wallpapers/` when a configured file is absent at the old prefix, preserving user configs across manual-to-package migration.
- **Clean release archives:** Added `.gitattributes` to exclude `AGENTS.md` and `.gitattributes` from `git archive` outputs while preserving historical docs (`PROJECT_HISTORY.md`, `CHANGELOG.md`, `docs/STAGE-*.md`, `docs/INSTALLATION-INCIDENT.md`).
- **Distribution & CI preparation:** Added `packaging/arch/` (`PKGBUILD`, `kohikode.install`, `.SRCINFO`, `MIGRATION.md`) and `.github/workflows/` (`ci.yml`, manual-only `package-arch.yml`, manual-only draft `release-prepare.yml`).

## Verification & packaging boundary

Final verification logs, paired benchmark data (`1.0.0` vs `0.23.8.3`), SHA-256 checksums, historical release inventory, Arch package test logs, AUR & signed Pacman repo preparation, and publication plan are stored in the Stage 9–10 review bundle outside the source tree.

## Publication status

All 1.0.0 preparation is **local only**. No commits, tags, GitHub releases, AUR packages, Pacman repositories, or website deployments have been published.
