#!/bin/sh
set -eu
here=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
wm=$(realpath "${1:-$here/../kohiko}")
if ! command -v xvfb-run >/dev/null || ! python3 -c 'import Xlib' >/dev/null 2>&1; then
    echo 'SKIP: missing Xvfb or Python Xlib'
    exit 0
fi
if [ "$#" -gt 0 ]; then shift; fi
KOHIKO_TEST_IPC_XVFB=1 xvfb-run -a -s '-noreset -screen 0 1280x720x24 -nolisten tcp' \
    python3 "$here/test_ipc_responsive_live.py" "$wm" "$@"
