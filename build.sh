#!/bin/sh
# build.sh — Unix analogue of build.bat: configure, build, smoke-test.
# Usage: ./build.sh [Debug|DebugAsan|UBSan|TSan|Release]   (Release by default)
# Debug keeps the tree in build/ (clangd reads compile_commands.json there);
# other configurations get their own directory.
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)

cfg=${1:-Release}
san=""
case "$cfg" in
Debug)   dir="$root/build" ;;
DebugAsan|Asan)
    cfg=Debug
    dir="$root/build/DebugAsan"
    san="-DBRED4_ASAN=ON"
    ;;
UBSan|Ubsan)
    cfg=Debug
    dir="$root/build/UBSan"
    san="-DBRED4_UBSAN=ON"
    ;;
TSan|Tsan)
    cfg=Debug
    dir="$root/build/TSan"
    san="-DBRED4_TSAN=ON"
    ;;
Release) dir="$root/build/Release" ;;
*)
    echo "usage: $0 [Debug|DebugAsan|UBSan|TSan|Release]" >&2
    exit 2
    ;;
esac
orig=${1:-Release}

gen=""
if command -v ninja >/dev/null 2>&1; then
    gen="-G Ninja"
elif [ "$(uname -s)" = Darwin ]; then
    echo "build.sh: Ninja not found — the macOS GUI, smoke and Swift test" \
         "targets will NOT be built; ctest counts will be lower." >&2
fi

# shellcheck disable=SC2086
cmake -S "$root" -B "$dir" $gen -DCMAKE_BUILD_TYPE="$cfg" $san

# swiftc compiles without dependency emission, so Ninja never learns that
# the Swift objects read the core headers: an edit there left stale
# *.swift.o behind (layout mismatch, SIGTRAP in the tests). Wiping them
# here, before Ninja plans, keeps the compiles and links consistent — a
# mid-build wipe would race already-planned link edges. Direct
# `cmake --build` / `ninja` calls bypass this and stay stale-object-prone.
stamp="$dir/.core_headers.stamp"
if [ -f "$stamp" ] && find "$root/src/core" "$root/src/platform/mac/bridging" \
        \( -name '*.h' -o -name '*.modulemap' \) -newer "$stamp" | grep -q .; then
    n=$(find "$dir" -name '*.swift.o' | wc -l)
    if [ "$n" -gt 0 ]; then
        find "$dir" -name '*.swift.o' -delete
        echo "build.sh: core headers changed, dropped $n Swift objects"
    fi
fi
touch "$stamp"

cmake --build "$dir" --parallel

# LSAN stays off: the core fixtures do not free their pools by design.
ASAN_OPTIONS=detect_leaks=0 "$dir/test_core"
echo "build.sh: ok ($orig in $dir)"
