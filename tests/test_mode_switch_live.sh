#!/bin/sh
# Real Settings clicks, policy changes, XIDs and client state on a private Xvfb.
set -u
ROOT=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
KOHIKO_BIN=${1:-$ROOT/kohiko}
KOHIKOCTL=${2:-$ROOT/kohikoctl}
TEST_CLIENT=${3:-$ROOT/build/x11_test_client}
SETTINGS=${4:-$ROOT/kohiko-settings}
. "$ROOT/tests/live/common.sh"
live_require Xvfb xdotool xprop
unset KOHIKO_STATE_DIR KOHIKO_CONFIG_PATH
live_init 670
live_write_config 'workspace.count=4
auto_start_programs=
general.focus_follows_mouse=false
launcher.file_search=true
general.window_management_mode=Rules
windowrule=app:Float mode:floating
windowrule=app:Full mode:fullscreen workspace:2
windowrule=app:Pinned workspace:4
custom.preference=preserve'
mkdir -p "$DATA_DIR"
cat > "$DATA_DIR/placement_habits" <<'DATA'
# kohiko-placement-habits v2
Learned 0 0 0 0 0 0 3 1 3 3
Pinned 0 0 0 0 0 0 3 1 3 3
DATA
live_start_wm
mode() { "$KOHIKOCTL" mode; }
check "$(mode)" Rules "Rules on startup"
live_open Learned
check "$(live_field Learned workspace)" 1 "Rules ignores learned destinations"
live_close "$LAST_PID" Learned
"$SETTINGS" >"$WORKDIR/settings.log" 2>&1 &
settings_pid=$!
LIVE_PIDS="$LIVE_PIDS $settings_pid"
live_wait_for 50 class_listed kohiko-settings || { cat "$WORKDIR/settings.log"; exit 1; }
sleep 0.3
id=$(live_field kohiko-settings id)
width=$(live_field kohiko-settings width)
height=$(live_field kohiko-settings height)
is_adaptive() { [ "$(mode)" = Adaptive ]; }
xdotool mousemove --window "$id" "$((width-85))" 140 click 1
xdotool mousemove --window "$id" "$((width-60))" "$((height-23))" click 1
live_wait_for 40 is_adaptive
check "$(mode)" Adaptive "Settings Save changes the running WM"
check "$(grep -c '^general.window_management_mode=Adaptive$' "$CONF")" 1 "Settings persists one value"
check "$(grep -c '^custom.preference=preserve$' "$CONF")" 1 "unrelated settings retained"
live_close "$settings_pid" kohiko-settings
live_open Learned
check "$(live_field Learned workspace)" 3 "Adaptive uses existing habits"
live_open Pinned
check "$(live_field Pinned workspace)" 4 "explicit rule beats habit"
live_open Tile
live_open Float
live_open Child --transient-for "$(live_field Float id)"
live_open Full
check "$(live_field Full fullscreen)" true "fullscreen client present"
check "$(live_field Float floating)" true "floating client present"
check "$(live_field Child floating)" true "transient client present"
float_id=$(live_field Float id)
xprop -id "$float_id" -f _NET_WM_STATE 32a -set _NET_WM_STATE _NET_WM_STATE_MAXIMIZED_VERT
sleep 0.3
state() {
    "$KOHIKOCTL" clients
    "$KOHIKOCTL" monitors
    for ws in 1 2 3 4; do "$KOHIKOCTL" tree "$ws"; done
    xprop -id "$float_id" _NET_WM_STATE
}
state > "$WORKDIR/before"
check_true "client maximize hint present" grep -q MAXIMIZED_VERT "$WORKDIR/before"
fd_count() { ls "/proc/$WM_PID/fd" | wc -l; }
rss() { awk '/^VmRSS:/ {print $2}' "/proc/$WM_PID/status"; }
# A previously applied search toggle must not force a full layout reload.
sed -i 's/^launcher.file_search=.*/launcher.file_search=false/' "$CONF"
"$KOHIKOCTL" reloadsearch >/dev/null || exit 1
paused() { "$KOHIKOCTL" launcher | grep -q '"file_search":false,"index_active":false'; }
live_wait_for 40 paused || exit 1
before_fd=$(fd_count)
before_rss=$(rss)
i=0
while [ "$i" -lt 40 ]; do
    if [ $((i%2)) = 0 ]; then target=Rules; else target=Adaptive; fi
    sed -i "s/^general.window_management_mode=.*/general.window_management_mode=$target/" "$CONF"
    "$KOHIKOCTL" reload >/dev/null || exit 1
    [ "$(mode)" = "$target" ] || exit 1
    state > "$WORKDIR/after"
    diff -u "$WORKDIR/before" "$WORKDIR/after" || exit 1
    i=$((i+1))
done
check_true "same WM after 40 changes with identical clients, geometry, monitors and BSP" kill -0 "$WM_PID"
check "$(fd_count)" "$before_fd" "stable WM descriptor count"
echo "WM RSS KiB before $before_rss after $(rss), descriptors $before_fd"
live_quit_wm
live_start_wm
check "$(mode)" Adaptive "restart reads selected mode"
check_true "restart retains paused search without opening the index" paused
check "$(live_field Float id)" "$float_id" "surviving window adopted once"
sed -i 's/^general.window_management_mode=.*/general.window_management_mode=invalid/' "$CONF"
"$KOHIKOCTL" reload >/dev/null
check "$(mode)" Rules "invalid mode falls back to Rules"
live_quit_wm
live_finish
