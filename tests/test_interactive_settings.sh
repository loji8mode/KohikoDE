#!/bin/sh
set -eu
here=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
wm=$(realpath "${1:-$here/../kohiko}")
ctl=$(realpath "${2:-$here/../kohikoctl}")
settings=$(realpath "${3:-$here/../kohiko-settings}")
for command in xvfb-run setxkbmap xdotool python3; do
    if ! command -v "$command" >/dev/null; then echo "SKIP: missing $command"; exit 0; fi
done
if ! python3 -c 'import Xlib, PIL' >/dev/null; then echo "SKIP: missing Python Xlib or Pillow"; exit 0; fi
unset DISPLAY WAYLAND_DISPLAY XAUTHORITY
export KOHIKO_NO_AUTO_VOLUMES=1
exec xvfb-run -a -s '-screen 0 1440x1000x24 -nolisten tcp' python3 "$here/test_interactive_settings.py" "$wm" "$ctl" "$settings"
