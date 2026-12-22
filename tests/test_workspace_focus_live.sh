#!/bin/sh
set -eu
here=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
wm=$(realpath "${1:-$here/../kohiko}")
ctl=$(realpath "${2:-$here/../kohikoctl}")
for tool in Xvfb xvfb-run xrandr python3; do
    if ! command -v "$tool" >/dev/null 2>&1; then echo "SKIP: missing $tool"; exit 0; fi
done
if ! python3 -c 'import Xlib' >/dev/null 2>&1; then
    echo 'SKIP: missing Python Xlib'
    exit 0
fi
single='-noreset -screen 0 1280x720x24 -nolisten tcp'
geometry=$single
topology=single
case $(Xvfb -help 2>&1) in
*-crtcs*)
    single="$single -crtcs 1@1280x720"
    geometry='-noreset -screen 0 2560x720x24 -crtcs 2@1280x720 -nolisten tcp'
    topology=dual
    ;;
esac
export KOHIKO_TEST_WORKSPACE_FOCUS=1
for mode in rules adaptive; do
    xvfb-run -a -s "$geometry" python3 "$here/test_workspace_focus_live.py" "$wm" "$ctl" "$mode"
    xvfb-run -a -s "$single" python3 "$here/test_new_window_focus_live.py" "$wm" "$ctl" "$mode" single
    if [ "$topology" = dual ]; then
        xvfb-run -a -s "$geometry" python3 "$here/test_new_window_focus_live.py" "$wm" "$ctl" "$mode" dual
    fi
done
