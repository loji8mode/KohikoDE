#!/bin/sh
set -eu
here=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
wm=$(realpath "${1:-$here/../kohiko}")
ctl=$(realpath "${2:-$here/../kohikoctl}")
share=$(realpath "${3:-$here/../kohiko-share}")
for tool in Xvfb xvfb-run xrandr python3; do
    if ! command -v "$tool" >/dev/null 2>&1; then echo "SKIP: missing $tool"; exit 0; fi
done
if ! python3 -c 'import PIL, Xlib' >/dev/null 2>&1; then
    echo 'SKIP: missing Python Pillow or Xlib'
    exit 0
fi
case $(Xvfb -help 2>&1) in
*-crtcs*)
    export KOHIKO_TEST_CAPTURE_DISPLAY=1
    exec xvfb-run -a -s '-noreset -screen 0 2560x720x24 -crtcs 2@1280x720 -nolisten tcp' \
        python3 "$here/test_capture_live.py" "$wm" "$ctl" "$share"
    ;;
esac
echo 'SKIP: Xvfb must support two RandR CRTCs for the live dual-output capture test'
