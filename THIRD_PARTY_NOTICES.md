# Third-Party Notices and Licensing

## KohikoDE Unified

KohikoDE Unified is licensed under the **MIT License**.
Copyright (c) 2026 loji8mode. See [`LICENSE`](LICENSE) for the full text.

## Bundled Third-Party Assets

### Lucide Icons

- **Location:** Embedded SVG path definitions in `include/UiIconAssets.h`.
- **Source:** https://github.com/lucide-icons/lucide/tree/800d7ece06c5849706e449a2de95437cdc769bf8/icons
- **License:** ISC License (Copyright (c) 2026 Lucide Icons and Contributors), plus MIT License for icons derived from Feather (Copyright (c) 2013-present Cole Bemis).
- **Full notice:** [`third_party/lucide/LICENSE`](third_party/lucide/LICENSE) (installed to `<prefix>/share/kohiko/LICENSE-Lucide` and `<prefix>/share/licenses/kohikode/LICENSE-Lucide`).

### Bundled Wallpapers and Icons

- `assets/wallpapers/*.png` and `assets/icons/kohiko-*.svg` are distributed as part of KohikoDE Unified under the repository MIT License unless otherwise noted.

## Dynamically Linked System Libraries (Not Bundled)

KohikoDE links dynamically against standard Arch Linux system libraries at build and runtime:

| Library / Package | Role | License |
| --- | --- | --- |
| `libx11`, `libxext`, `libxft`, `libxrandr`, `libxss` | X11 window management, text, outputs, idle detection | MIT |
| `fontconfig` | Font discovery and fallback | MIT-style |
| `imlib2` | Wallpaper/image decoding and scaling | Imlib2 (BSD-like) |
| `cairo` | Vector UI rendering | LGPL-2.1 / MPL-1.1 |
| `glib2` (`gio-unix-2.0`, `gobject-2.0`) | Desktop entry discovery, MIME/URI dispatch | LGPL-2.1-or-later |
| `gdk-pixbuf2` | Image decoding helper for librsvg | LGPL-2.0-or-later |
| `librsvg` | SVG icon rasterization | LGPL-2.1-or-later |
| `sqlite` | Persistent local filename index (FTS5 trigrams) | Public Domain |
| `pam` | Lock-screen authentication | BSD-3-Clause / GPL-2.0 |
| `dbus` | Session/system bus IPC, notifications, NM/BlueZ | AFL-2.1 / GPL-2.0-or-later |
| `libpipewire` | Native audio control backend | MIT |
| `shared-mime-info`, `xdg-utils`, `ttf-dejavu` | Runtime MIME database, opener fallback, base fonts | GPL / MIT / Bitstream Vera |
| `glibc`, `libgcc`, `libstdc++` | Standard C/C++ runtime | LGPL / GPL-3.0 with GCC Runtime Exception |
