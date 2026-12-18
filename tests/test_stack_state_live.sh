#!/bin/sh
set -eu
ROOT=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
KOHIKO_BIN=${1:-$ROOT/kohiko}
KOHIKOCTL=${2:-$ROOT/kohikoctl}
export TEST_CLIENT="$KOHIKO_BIN"
# shellcheck source=tests/live/common.sh
. "$ROOT/tests/live/common.sh"
live_require Xvfb python3
python3 -c 'from Xlib.ext import xtest' || { echo 'SKIP: python-xlib unavailable'; exit 0; }
live_init 740
live_write_config 'workspace.count=4
auto_start_programs=
general.window_management_mode=Rules
general.focus_follows_mouse=false
general.bar_height=26
bind=SUPER+M maximize
bind=SUPER+SHIFT+2 movetoworkspace 2
windowrule=app:Float mode:floating'
for phase in fresh restart; do
    # The helper accepts optional environment overrides, not the binary paths.
    # shellcheck disable=SC2119
    live_start_wm
    set --
    if [ "$phase" = restart ]; then set -- restart; fi
    python3 "$ROOT/tests/live/stack_state.py" "$KOHIKOCTL" "$CONF" "$@" || { cat "$WORKDIR/kohiko.log"; exit 1; }
    "$KOHIKOCTL" dispatch quit >/dev/null
    wait "$WM_PID" || { cat "$WORKDIR/kohiko.log"; exit 1; }
    WM_PID=""
done
