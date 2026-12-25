#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
for tool in xvfb-run python3; do
    command -v "$tool" >/dev/null 2>&1 || { echo "SKIP: $tool missing"; exit 0; }
done
run() {
    env -u DISPLAY -u WAYLAND_DISPLAY -u XAUTHORITY \
        KOHIKO_NATIVE_TEST_MODE="$1" KOHIKO_NATIVE_TEST_DUAL="$2" \
        xvfb-run -a -s "$3" python3 "$root/tests/test_emoji_picker_live.py" "$wm" "$ctl" "$clip"
}
single="-screen 0 1280x800x24 -noreset -nolisten tcp"
dual=""
case $(Xvfb -help 2>&1) in
*-crtcs*)
    single="$single -crtcs 1@1280x800"
    dual="-screen 0 2560x800x24 -crtcs 2@1280x800 -noreset -nolisten tcp"
    ;;
esac
wm=${1:-$root/kohiko}
ctl=${2:-$root/kohikoctl}
clip=${3:-$root/kohiko-clipboard}
run Rules 0 "$single"
if [ -n "$dual" ]; then
    run Adaptive 1 "$dual"
else
    run Adaptive 0 "$single"
fi
