#!/bin/sh
# clean.sh — remove the build trees (build/ holds Debug, build/Release the
# rest). Sources and settings stay untouched.
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)

if [ ! -f "$root/CMakeLists.txt" ]; then
    echo "clean.sh: run it from the source checkout" >&2
    exit 2
fi

rm -rf "$root/build"
echo "clean.sh: removed $root/build"
