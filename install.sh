#!/bin/sh
# install.sh — install br4 into PREFIX (default ~/.local).
# Release trees win over a Debug tree when both are configured.
# Usage: ./install.sh [PREFIX]
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)

prefix=${1:-$HOME/.local}
if [ -f "$root/build/Release/CMakeCache.txt" ]; then
    dir="$root/build/Release"
elif [ -f "$root/build/CMakeCache.txt" ]; then
    dir="$root/build"
else
    echo "install.sh: no configured build; run ./build.sh first" >&2
    exit 2
fi

cmake --install "$dir" --prefix "$prefix"
echo "install.sh: installed $prefix/bin/br4"
