#!/bin/sh
#
# probe_keys.sh — build and run the terminal key probe that sits beside
# this script. No project build, no root, no cmake.
#
#   sh probe_keys.sh            interactive: press keys, Ctrl+Q quits
#   sh probe_keys.sh --dump     decode a captured byte stream (stdin)
#
# The compiler is taken from CC, else cc/gcc/clang from PATH. -std=gnu99
# keeps POSIX declarations (termios, poll) and C99 loops on old gcc.

set -u

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd) || exit 2
src="$here/probe_keys.c"
out="${TMPDIR:-/tmp}/probe_keys"

if [ ! -f "$src" ]; then
    echo "probe_keys.sh: $src not found" >&2
    exit 2
fi

compiler=
for c in "${CC:-}" cc gcc clang; do
    [ -n "$c" ] || continue
    if command -v "$c" >/dev/null 2>&1; then
        compiler=$c
        break
    fi
done
if [ -z "$compiler" ]; then
    echo "probe_keys.sh: no C compiler found (tried CC/cc/gcc/clang)" >&2
    exit 2
fi

if ! "$compiler" -std=gnu99 -O2 -o "$out" "$src"; then
    echo "probe_keys.sh: compile failed" >&2
    exit 1
fi

exec "$out" "$@"
