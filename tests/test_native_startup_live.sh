#!/bin/sh
# No access to the logged-in user's D-Bus session, device services or audio graph.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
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
for name in settings network bluetooth audio; do
    "$BIN/kohiko-$name" >"$tmp/log" 2>&1 & app=$!
    id=$(timeout 8 xdotool search --sync --onlyvisible --class "^kohiko-$name$" | head -1)
    [ -n "$id" ] || { echo "FAIL: $name did not map"; cat "$tmp/log"; "$BIN/kohikoctl" clients; exit 1; }
    "$BIN/kohikoctl" activewindow | grep -q "\"id\":$id," || exit 1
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
