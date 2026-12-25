#!/bin/sh
set -eu
here=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
wm=$(realpath "${1:-$here/../kohiko}")
ctl=$(realpath "${2:-$here/../kohikoctl}")
settings=$(realpath "${3:-$here/../kohiko-settings}")
env -u DISPLAY -u WAYLAND_DISPLAY -u XAUTHORITY -u KOHIKO_CONFIG_PATH \
    xvfb-run -a -s "-screen 0 1280x800x24" \
    python3 "$here/test_bootsplash_preview_live.py" "$wm" "$ctl" "$settings"
