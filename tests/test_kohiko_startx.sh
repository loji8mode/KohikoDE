#!/bin/sh
# Regression test for scripts/kohiko-startx: verifies clean Xorg flags
# (`-background none -quiet`), silent tty stdout/stderr logging, slow startup
# handling, and guaranteed VT recovery + visible diagnostics on failure.

set -eu

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
LAUNCHER="$SCRIPT_DIR/../scripts/kohiko-startx"
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT

PASS=0
check() {
    if [ "$1" = "$2" ]; then
        PASS=$((PASS + 1))
        echo "  PASS: $3"
    else
        echo "  FAIL: $3 (expected [$2], got [$1])" >&2
        exit 1
    fi
}

cat > "$TMP/mock-startx" <<'EOF'
#!/bin/sh
printf '%s\n' "$*" > "$MOCK_ARGS"
echo "Xorg banner noise that must not pollute tty1"
echo "Xorg diagnostic line" >&2
if [ "${MOCK_SLEEP:-0}" != "0" ]; then
    sleep "$MOCK_SLEEP"
fi
exit "${MOCK_RC:-0}"
EOF

cat > "$TMP/mock-helper" <<'EOF'
#!/bin/sh
printf '%s\n' "$*" >> "$MOCK_HELPER_LOG"
exit 0
EOF

chmod +x "$TMP/mock-startx" "$TMP/mock-helper"

# 1. Normal launch: passes -nolisten tcp -background none -quiet, logs cleanly, calls restore-vt
: > "$TMP/helper.log"
out=$(env -i HOME="$TMP" PATH=/usr/bin:/bin \
    KOHIKO_STARTX_BIN="$TMP/mock-startx" \
    KOHIKO_BOOTSPLASH_HELPER="$TMP/mock-helper" \
    KOHIKO_STARTX_LOG="$TMP/state/startx.log" \
    MOCK_ARGS="$TMP/args.txt" \
    MOCK_HELPER_LOG="$TMP/helper.log" \
    sh "$LAUNCHER" 2>&1)
rc=$?
check "$rc" "0" "normal launch exits 0"
check "$out" "" "normal launch prints no banner noise to tty"
check "$(cat "$TMP/args.txt")" "-- -nolisten tcp -background none -quiet" "passes -background none -quiet"
grep -Fq "Xorg banner noise" "$TMP/state/startx.log" || { echo "FAIL: log missing stdout"; exit 1; }
grep -Fq "restore-vt tty1" "$TMP/helper.log" || { echo "FAIL: restore-vt not invoked on exit"; exit 1; }
echo "  PASS: stdout logged and restore-vt invoked"

# 2. Custom ~/.xserverrc is preserved alongside -background none -quiet
: > "$TMP/helper.log"
touch "$TMP/.xserverrc"
env -i HOME="$TMP" PATH=/usr/bin:/bin \
    KOHIKO_STARTX_BIN="$TMP/mock-startx" \
    KOHIKO_BOOTSPLASH_HELPER="$TMP/mock-helper" \
    KOHIKO_STARTX_LOG="$TMP/state/startx2.log" \
    MOCK_ARGS="$TMP/args2.txt" \
    MOCK_HELPER_LOG="$TMP/helper.log" \
    sh "$LAUNCHER" >/dev/null 2>&1
check "$(cat "$TMP/args2.txt")" "-- $TMP/.xserverrc -background none -quiet" "preserves custom .xserverrc"

# 3. Slow graphical startup waits cleanly without premature termination
: > "$TMP/helper.log"
env -i HOME="$TMP" PATH=/usr/bin:/bin \
    KOHIKO_STARTX_BIN="$TMP/mock-startx" \
    KOHIKO_BOOTSPLASH_HELPER="$TMP/mock-helper" \
    KOHIKO_STARTX_LOG="$TMP/state/startx3.log" \
    MOCK_ARGS="$TMP/args3.txt" \
    MOCK_HELPER_LOG="$TMP/helper.log" \
    MOCK_SLEEP=1 \
    sh "$LAUNCHER" >/dev/null 2>&1
check "$?" "0" "slow startup completes cleanly"
grep -Fq "restore-vt tty1" "$TMP/helper.log" || { echo "FAIL: restore-vt missing after slow run"; exit 1; }

# 4. Failed graphical startup signals handoff failure, restores VT, prints diagnostics, propagates exit code
: > "$TMP/helper.log"
mkdir -p "$TMP/handoff"
set +e
err=$(env -i HOME="$TMP" PATH=/usr/bin:/bin \
    KOHIKO_STARTX_BIN="$TMP/mock-startx" \
    KOHIKO_BOOTSPLASH_HELPER="$TMP/mock-helper" \
    KOHIKO_BOOTSPLASH_HANDOFF_DIR="$TMP/handoff" \
    KOHIKO_PLYMOUTH_PID_FILE="$TMP/no-plymouth.pid" \
    KOHIKO_STARTX_LOG="$TMP/state/startx4.log" \
    MOCK_ARGS="$TMP/args4.txt" \
    MOCK_HELPER_LOG="$TMP/helper.log" \
    MOCK_RC=1 \
    sh "$LAUNCHER" 2>&1)
rc=$?
set -e
check "$rc" "1" "failed startx exit code propagated"
test -f "$TMP/handoff/failed" || { echo "FAIL: failure marker not created"; exit 1; }
grep -Fq "restore-vt tty1" "$TMP/helper.log" || { echo "FAIL: restore-vt missing after failure"; exit 1; }
printf '%s' "$err" | grep -Fq "failed to start (exit 1)" || { echo "FAIL: missing failure diagnostic"; exit 1; }
printf '%s' "$err" | grep -Fq "Xorg diagnostic line" || { echo "FAIL: missing log tail"; exit 1; }
echo "  PASS: failure signals handoff failed, restores VT, and displays log diagnostics"

echo "ALL kohiko-startx checks passed ($PASS assertions)."
