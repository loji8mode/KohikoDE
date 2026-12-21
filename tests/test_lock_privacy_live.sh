#!/bin/sh
set -eu
here=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
fixture=$(realpath "${1:-$here/../build/kohiko-lock-fixture}")
ctl=$(realpath "${2:-$here/../kohikoctl}")
for tool in Xvfb xvfb-run dbus-run-session xrandr python3; do
    if ! command -v "$tool" >/dev/null 2>&1; then echo "SKIP: missing $tool"; exit 0; fi
done
if ! python3 -c 'import dbus, gi, Xlib' >/dev/null 2>&1; then
    echo 'SKIP: missing Python D-Bus, GObject or Xlib'
    exit 0
fi
export KOHIKO_TEST_LOCK_FIXTURE=1
single='-screen 0 1280x720x24 -noreset -nolisten tcp'
dual=''
case $(Xvfb -help 2>&1) in
*-crtcs*)
    single="$single -crtcs 1@1280x720"
    dual='-screen 0 2560x720x24 -crtcs 2@1280x720 -noreset -nolisten tcp'
    ;;
esac
for mode in rules adaptive; do
    dbus-run-session -- xvfb-run -a -s "$single" \
        python3 "$here/test_lock_privacy_live.py" "$fixture" "$ctl" "$mode" single
    if [ -n "$dual" ]; then
        dbus-run-session -- xvfb-run -a -s "$dual" \
            python3 "$here/test_lock_privacy_live.py" "$fixture" "$ctl" "$mode" dual
    fi
done
