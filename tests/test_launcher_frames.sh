#!/bin/sh
set -eu
root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
unset DISPLAY WAYLAND_DISPLAY XAUTHORITY DBUS_SESSION_BUS_ADDRESS KOHIKO_CONFIG_PATH KOHIKO_STATE_DIR
export PYTHONDONTWRITEBYTECODE=1 KOHIKO_TEST_XVFB=1
exec xvfb-run -a -n 1840 -s "-screen 0 1280x800x24 -nolisten tcp" \
    python3 "$root/tests/test_launcher_frames.py" "${1:-$root/kohiko}"
