#!/bin/sh
set -eu
here=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
wm=$(realpath "${1:-$here/../kohiko}")
network=$(realpath "${2:-$here/../kohiko-network-tray}")
bluez=$(realpath "${3:-$here/../kohiko-bluetooth-tray}")
for tool in xvfb-run dbus-run-session python3; do
    if ! command -v "$tool" >/dev/null 2>&1; then echo "SKIP: missing $tool"; exit 0; fi
done
if ! python3 -c 'import dbus, gi, PIL, Xlib' >/dev/null 2>&1; then
    echo 'SKIP: missing Python D-Bus, GObject, Pillow or Xlib'
    exit 0
fi
xvfb-run -a -s '-screen 0 1920x1080x24 -nolisten tcp' \
    dbus-run-session -- python3 "$here/test_panel_devices_live.py" "$wm" "$network" "$bluez"
