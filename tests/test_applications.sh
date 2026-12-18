#!/bin/sh
set -eu
root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
# The GUI probe must never use an inherited desktop or session bus.
unset DISPLAY WAYLAND_DISPLAY XAUTHORITY DBUS_SESSION_BUS_ADDRESS
exec xvfb-run -a -n 1320 -s "-screen 0 1280x800x24" python3 "$root/tests/test_applications.py" \
    "${1:-$root/kohiko-open}" "${2:-$root/kohiko-settings}"
