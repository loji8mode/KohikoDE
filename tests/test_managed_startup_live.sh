#!/bin/sh
set -eu
here=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
wm=$(realpath "${1:-$here/../kohiko}")
ctl=$(realpath "${2:-$here/../kohikoctl}")
settings=$(realpath "${3:-$here/../kohiko-settings}")
client=$(realpath "${4:-$here/../build/x11_test_client}")
for command in xvfb-run python3; do
    if ! command -v "$command" >/dev/null; then echo "SKIP: missing $command"; exit 0; fi
done
if ! python3 -c 'import Xlib, PIL' >/dev/null; then echo "SKIP: missing Python Xlib or Pillow"; exit 0; fi
unset DISPLAY WAYLAND_DISPLAY XAUTHORITY
export KOHIKO_NO_AUTO_VOLUMES=1
exec xvfb-run -a -s '-screen 0 1280x800x24 -nolisten tcp' python3 "$here/test_managed_startup_live.py" "$wm" "$ctl" "$settings" "$client"
