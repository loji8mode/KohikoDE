#!/bin/sh
set -eu
here=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
wm=$(realpath "${1:-$here/../kohiko}")
ctl=$(realpath "${2:-$here/../kohikoctl}")
for tool in Xvfb xvfb-run python3; do
    if ! command -v "$tool" >/dev/null 2>&1; then echo "SKIP: missing $tool"; exit 0; fi
done
if ! python3 -c 'import Xlib.ext.composite' >/dev/null 2>&1; then
    echo 'SKIP: missing Python Xlib Composite support'
    exit 0
fi
for mode in rules adaptive; do
    KOHIKO_TEST_NATIVE_CAPTURE=1 xvfb-run -a -s '-screen 0 1280x800x24 -nolisten tcp' \
        python3 "$here/test_native_capture_live.py" "$wm" "$ctl" "$mode"
done
