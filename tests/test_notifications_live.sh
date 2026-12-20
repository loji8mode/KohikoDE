#!/bin/sh
set -eu
here=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
wm=$(realpath "${1:-$here/../kohiko}")
ctl=$(realpath "${2:-$here/../kohikoctl}")
for tool in xvfb-run dbus-run-session python3; do
    if ! command -v "$tool" >/dev/null 2>&1; then echo "SKIP: missing $tool"; exit 0; fi
done
if ! python3 -c 'import dbus, gi, Xlib, PIL' >/dev/null 2>&1; then
    echo 'SKIP: missing python-dbus, python-gobject, Python Pillow or python-xlib'
    exit 0
fi
dbus-run-session -- xvfb-run -a -s '-screen 0 1280x800x24 -nolisten tcp' \
    python3 "$here/test_notifications_live.py" "$wm" "$ctl"
