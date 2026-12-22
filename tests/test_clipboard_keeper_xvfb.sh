#!/bin/sh
# Run via xvfb-run -a sh tests/test_clipboard_keeper_xvfb.sh
set -eu
ROOT=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
CLIPBOARD_EXE=${KOHIKO_CLIPBOARD_BINARY:-"$ROOT/kohiko-clipboard"}
TEST_CLIENT_EXE=${KOHIKO_TEST_CLIENT_BINARY:-"$ROOT/build/test_clipboard_live"}
# The clipboard CLI uses AF_UNIX. A long build TMPDIR can exceed sun_path.
TMPDIR_TEST=$(mktemp -d /tmp/kohiko-clipboard.XXXXXXXX)
cleanup() {
    [ -z "${owner:-}" ] || kill "$owner" 2>/dev/null || :
    [ -z "${keeper:-}" ] || kill "$keeper" 2>/dev/null || :
    [ -z "${keeper:-}" ] || wait "$keeper" 2>/dev/null || :
    rm -rf "$TMPDIR_TEST"
}
trap cleanup EXIT INT TERM
export XDG_RUNTIME_DIR="$TMPDIR_TEST"
"$CLIPBOARD_EXE" --daemon > "$TMPDIR_TEST/manager.log" 2>&1 & keeper=$!
i=0
until "$CLIPBOARD_EXE" --status >/dev/null 2>&1; do
    i=$((i+1)); [ "$i" -lt 40 ] || { cat "$TMPDIR_TEST/manager.log"; exit 1; }
    sleep 0.05
done
"$TEST_CLIENT_EXE" owner 'Привіт — clipboard survives' > "$TMPDIR_TEST/owner.log" 2>&1 & owner=$!
i=0
until grep -q READY "$TMPDIR_TEST/owner.log"; do
    i=$((i+1)); [ "$i" -lt 40 ] || exit 1
    sleep 0.05
done
# Give the async X11 conversion time to complete while source is still alive.
i=0
until "$CLIPBOARD_EXE" --history | grep -q 'clipboard survives'; do
    i=$((i+1)); [ "$i" -lt 40 ] || { echo 'capture failed'; cat "$TMPDIR_TEST/manager.log"; exit 1; }
    sleep 0.05
done
kill "$owner"; wait "$owner" 2>/dev/null || :; owner=''
# XFixes now observes the owner disappearing and takes over CLIPBOARD.
i=0
until [ "$("$TEST_CLIENT_EXE" paste 2>/dev/null)" = 'Привіт — clipboard survives' ]; do
    i=$((i+1)); [ "$i" -lt 40 ] || { echo 'clipboard not retained'; cat "$TMPDIR_TEST/manager.log"; exit 1; }
    sleep 0.05
done
printf 'PASS: clipboard survives original owner exit\n'
# Confirm history CLI and restore the same item.
"$CLIPBOARD_EXE" --pick 0 >/dev/null
[ "$("$TEST_CLIENT_EXE" paste)" = 'Привіт — clipboard survives' ]
"$CLIPBOARD_EXE" --clear >/dev/null
[ "$("$CLIPBOARD_EXE" --history)" = 'Clipboard history is empty' ]
printf 'PASS: history select and clear\n'
# A second owner copying a much larger text selection must still be saved.
"$TEST_CLIENT_EXE" owner LARGE-END --large > "$TMPDIR_TEST/large-owner.log" 2>&1 & owner=$!
i=0
until grep -q READY "$TMPDIR_TEST/large-owner.log"; do
    i=$((i+1)); [ "$i" -lt 40 ] || exit 1
    sleep 0.05
done
i=0
until "$CLIPBOARD_EXE" --history | grep -q 'AAAA'; do
    i=$((i+1)); [ "$i" -lt 40 ] || exit 1
    sleep 0.05
done
kill "$owner"; wait "$owner" 2>/dev/null || :; owner=''
i=0
until [ "$("$TEST_CLIENT_EXE" paste 2>/dev/null | wc -c)" -eq 150009 ]; do
    i=$((i+1)); [ "$i" -lt 40 ] || { echo 'large clipboard INCR failed'; cat "$TMPDIR_TEST/manager.log"; exit 1; }
    sleep 0.05
done
printf 'PASS: large text retained with INCR transfer\n' 

# Binary clipboard targets, e.g. image/png, are copied without treating bytes
# as text and must be available after the application closes.
"$TEST_CLIENT_EXE" owner ignored --png > "$TMPDIR_TEST/image-owner.log" 2>&1 & owner=$!
i=0
until grep -q READY "$TMPDIR_TEST/image-owner.log"; do
    i=$((i+1)); [ "$i" -lt 40 ] || exit 1
    sleep 0.05
done
i=0
until "$CLIPBOARD_EXE" --history | grep -q 'image/png'; do
    i=$((i+1)); [ "$i" -lt 40 ] || exit 1
    sleep 0.05
done
kill "$owner"; wait "$owner" 2>/dev/null || :; owner=''
i=0
until [ "$("$TEST_CLIENT_EXE" paste --png 2>/dev/null | wc -c)" -eq 14 ]; do
    i=$((i+1)); [ "$i" -lt 40 ] || { echo 'binary clipboard failed'; cat "$TMPDIR_TEST/manager.log"; exit 1; }
    sleep 0.05
done
printf 'PASS: binary image MIME retained after owner exit\n'
