#!/bin/sh
set -eu
here=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
wm=$(realpath "${1:-$here/../kohiko}")
native=$(realpath "${2:-$here/../kohiko-network-tray}")
if ! command -v xvfb-run >/dev/null || ! python3 -c 'import Xlib' >/dev/null 2>&1 || [ ! -x "$native" ]; then
    echo 'SKIP: missing Xvfb, Python Xlib or native Network tray'
    exit 0
fi
KOHIKO_TEST_TRAY_RESTART=1 xvfb-run -a -s '-screen 0 1280x720x24 -nolisten tcp -noreset' \
    python3 "$here/test_tray_restart_live.py" "$wm" "$native"
