#!/bin/sh
# build.sh — Unix analogue of build.bat: configure, build, smoke-test.
# Usage: ./build.sh [Debug|Release]   (Release by default)
# Debug keeps the tree in build/ (clangd reads compile_commands.json there);
# other configurations get their own directory.
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)

cfg=${1:-Release}
case "$cfg" in
Debug)   dir="$root/build" ;;
Release) dir="$root/build/Release" ;;
*)
    echo "usage: $0 [Debug|Release]" >&2
    exit 2
    ;;
esac

gen=""
if command -v ninja >/dev/null 2>&1; then
    gen="-G Ninja"
fi

# shellcheck disable=SC2086
cmake -S "$root" -B "$dir" $gen -DCMAKE_BUILD_TYPE="$cfg"
cmake --build "$dir" --parallel

"$dir/test_core"
echo "build.sh: ok ($cfg in $dir)"
