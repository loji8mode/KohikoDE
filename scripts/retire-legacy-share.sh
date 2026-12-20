#!/bin/sh
# Migrate the two files installed by 0.23.7. Never touch a user's data
# directory, a foreign replacement, or a path outside the destination.
set -eu
destination=$1
prefix=$2
case $prefix in
    /*) ;;
    *) echo 'Invalid install prefix for legacy capture cleanup.' >&2; exit 1 ;;
esac
boundary=$(CDPATH='' cd -P -- "${destination:-/}" && pwd)
retire()
{
    path=$destination$prefix/$1
    if [ ! -e "$path" ] && [ ! -L "$path" ]; then return; fi
    directory=$(CDPATH='' cd -P -- "${path%/*}" && pwd)
    case "$directory/" in
        "${boundary%/}/"*) ;;
        *) echo "Retaining $path outside the staging root." >&2; return ;;
    esac
    if [ -L "$path" ] || [ ! -f "$path" ] || ! LC_ALL=C grep -aFq -- "$2" "$path"; then
        echo "Retaining unrecognized file at $path." >&2
        return
    fi
    echo "Removing retired 0.23.7 file $path"
    rm -- "$path"
}
retire bin/kohiko-share '_KOHIKO_SHARE_PREVIEW'
retire share/applications/kohiko-share.desktop 'Comment=Choose and preview an X11 screen-sharing source'
