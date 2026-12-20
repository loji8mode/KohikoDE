#!/bin/sh
set -eu
here=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
wm=$(realpath "${1:-$here/../kohiko}")
ctl=$(realpath "${2:-$here/../kohikoctl}")
for tool in xvfb-run setxkbmap python3; do
    if ! command -v "$tool" >/dev/null 2>&1; then echo "SKIP: missing $tool"; exit 0; fi
done
if ! python3 -c 'import PIL, Xlib' >/dev/null 2>&1; then
    echo 'SKIP: missing Python Pillow or Xlib'
    exit 0
fi
for size in 1920x1080 640x480; do
    xvfb-run -a -s "-screen 0 ${size}x24 -nolisten tcp" \
        python3 "$here/test_panel_live.py" "$wm" "$ctl"
done
