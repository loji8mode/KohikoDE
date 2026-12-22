#!/bin/sh
# No access to the logged-in user's D-Bus session, device services or audio graph.
set -eu
ROOT=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
BIN=${1:-$ROOT}
for tool in Xvfb xdotool xvfb-run; do
    command -v "$tool" >/dev/null || { echo "SKIP: missing $tool"; exit 0; }
done
if [ "${2:-}" != "--inside" ]; then
    exec xvfb-run -a -s "-screen 0 1600x900x24 -nolisten tcp" sh "$0" "$BIN" --inside
fi
tmp=$(mktemp -d)
export HOME=$tmp XDG_CONFIG_HOME=$tmp/.config XDG_RUNTIME_DIR=$tmp/run XDG_DATA_HOME=$tmp/data
export XDG_CONFIG_DIRS=$tmp/empty XDG_CACHE_HOME=$tmp/cache XDG_STATE_HOME=$tmp/state
export DBUS_SESSION_BUS_ADDRESS=unix:path=$tmp/absent DBUS_SYSTEM_BUS_ADDRESS=unix:path=$tmp/absent
unset KOHIKO_STATE_DIR KOHIKO_CONFIG_PATH PIPEWIRE_REMOTE PIPEWIRE_RUNTIME_DIR
mkdir -p "$HOME/.config/kohiko" "$XDG_RUNTIME_DIR"
chmod 700 "$XDG_RUNTIME_DIR"
echo 'auto_start_programs=' > "$HOME/.config/kohiko/kohiko.conf"
cleanup() {
    [ -z "${app:-}" ] || kill "$app" 2>/dev/null || :
    [ -z "${wm:-}" ] || kill "$wm" 2>/dev/null || :
    rm -rf "$tmp"
}
trap cleanup EXIT
"$BIN/kohiko" >"$tmp/wm" 2>&1 & wm=$!
i=0
until "$BIN/kohikoctl" mode >/dev/null 2>&1; do
    i=$((i+1)); [ "$i" -lt 80 ] || { cat "$tmp/wm"; exit 1; }; sleep 0.1
done
export PATH="$BIN:$PATH"
for name in settings network bluetooth audio; do
    "$BIN/kohiko-$name" >"$tmp/log" 2>&1 & app=$!
    id=$(timeout 8 xdotool search --sync --onlyvisible --class "^kohiko-$name$" | head -1)
    [ -n "$id" ] || { echo "FAIL: $name did not map"; cat "$tmp/log"; "$BIN/kohikoctl" clients; exit 1; }
    "$BIN/kohikoctl" activewindow | grep -q "\"id\":$id," || exit 1
    if [ "$name" = settings ]; then
        xdotool mousemove --window "$id" 55 132 click 1
        for state in false true; do
            xdotool mousemove --window "$id" 300 75 click 1
            i=0
            until "$BIN/kohikoctl" launcher | grep -q "\"file_search\":$state"; do
                i=$((i+1)); [ "$i" -lt 50 ] || { cat "$tmp/log"; exit 1; }; sleep 0.05
            done
            grep -q "^launcher.file_search=$state" "$HOME/.config/kohiko/kohiko.conf"
        done
        echo 'PASS: Settings applies file search switches to the running WM without Save'
    fi
    if [ "$name" = network ] && command -v xclip >/dev/null; then
        width=$(xdotool getwindowgeometry --shell "$id" | sed -n 's/^WIDTH=//p')
        left=20
        if [ "$width" -gt 1000 ]; then left=$(( (width-960)/2 )); fi
        xdotool mousemove --window "$id" "$((left+84))" 139 click 1 type --delay 12 'wifi search'
        xdotool key Home ctrl+Right ctrl+shift+End ctrl+c
        test "$(timeout 3 xclip -selection clipboard -target UTF8_STRING -o)" = search
        xdotool mousemove --window "$id" "$((left+40))" 139 mousedown 1 mousemove --window "$id" "$((left+320))" 139 mouseup 1 key ctrl+c
        test "$(timeout 3 xclip -selection clipboard -target UTF8_STRING -o)" = 'wifi search'
        xdotool key ctrl+x ctrl+z ctrl+a ctrl+c
        test "$(timeout 3 xclip -selection clipboard -target UTF8_STRING -o)" = 'wifi search'
        echo 'PASS: network keyboard, drag selection, clipboard and undo after filtering'
    fi
    if [ "$name" = network ] && python3 -c 'import Xlib' 2>/dev/null; then
        python3 - "$id" <<'PYTEST'
from pathlib import Path
import sys
import time
from Xlib import X, display

d = display.Display()
w = d.create_resource_object('window', int(sys.argv[1]))
def pixel():
    return w.get_image(5, 52, 1, 1, X.ZPixmap, 0xffffffff).data[:3]

before = pixel()
conf = Path.home() / '.config/kohiko/kohiko.conf'
new = conf.with_suffix('.next')
new.write_text(conf.read_text() + '\nbar.background=0x2b163d\nbar.active=0xffc67a\nui.font=DejaVu Sans:pixelsize=15\n')
new.replace(conf)
for _ in range(100):
    if pixel() == bytes((0x3d, 0x16, 0x2b)):
        break
    time.sleep(.02)
else:
    raise AssertionError(f'theme reload did not paint configured background, initial pixel {before!r}')
assert before != pixel()
print('PASS: open native window follows saved theme and custom font')
d.close()
PYTEST
    fi
    "$BIN/kohikoctl" dispatch close
    i=0
    while kill -0 "$app" 2>/dev/null; do
        i=$((i+1)); [ "$i" -lt 60 ] || { echo "FAIL: $name did not close"; exit 1; }; sleep 0.1
    done
    wait "$app"
    app=
    echo "PASS: $name mapped and exited cleanly"
done
"$BIN/kohikoctl" quit
wait "$wm"
wm=
