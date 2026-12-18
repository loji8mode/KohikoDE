#!/bin/sh
# Skip occupied displays (including an outer xvfb-run). Never unlink a lock
# or socket. Callers still check again before starting their own server.
set -eu
candidate=$1
while [ -e "/tmp/.X${candidate}-lock" ] || [ -e "/tmp/.X11-unix/X${candidate}" ]; do
    candidate=$((candidate + 1))
    if [ "$candidate" -ge 65535 ]; then
        echo "No free Xvfb display found" >&2
        exit 1
    fi
done
printf '%s\n' "$candidate"
