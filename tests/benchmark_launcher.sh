#!/bin/sh
set -eu
root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
unset DISPLAY WAYLAND_DISPLAY XAUTHORITY KOHIKO_CONFIG_PATH KOHIKO_STATE_DIR XDG_SESSION_ID
export KOHIKO_TEST_XVFB=1 DBUS_SESSION_BUS_ADDRESS="unix:path=/dev/null"
exec xvfb-run -a -n 2024 -s '-screen 0 1920x1080x24 -nolisten tcp' \
    python3 -B "$root/tests/benchmark_launcher.py" "${1:-$root/kohiko}" "${2:-7}"
