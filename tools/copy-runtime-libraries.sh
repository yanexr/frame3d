#!/bin/sh
set -eu
destination=$1
shift
mkdir -p "$destination"
dependencies=$(ldd "$@")
if printf '%s\n' "$dependencies" | grep -q 'not found'; then
    printf '%s\n' "$dependencies" >&2
    exit 1
fi
printf '%s\n' "$dependencies" | awk '/=> \// { print $3 } $1 ~ /^\// && NF > 1 { print $1 }' |
    sort -u | while IFS= read -r library; do
        cp -L --parents "$library" "$destination"
        if command -v strip >/dev/null 2>&1; then
            strip --strip-unneeded "$destination$library" 2>/dev/null || true
        fi
    done
