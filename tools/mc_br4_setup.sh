#!/bin/sh
# mc_br4_setup.sh — make br4 the external editor of Midnight Commander:
#   [Misc] use_internal_edit=0  in the mc ini
#   export EDITOR=br4           in ~/.bashrc
# Idempotent: re-running keeps a single key and a single export line.
set -eu

if ! command -v br4 >/dev/null 2>&1; then
    echo "warning: br4 is not in PATH (./install.sh puts it into ~/.local/bin)"
fi

# mc -F prints the paths it uses; the XDG location is the 4.8 default.
dir=""
if command -v mc >/dev/null 2>&1; then
    dir=$(mc -F 2>/dev/null | awk -F': ' '/User data:/{print $2; exit}')
fi
if [ -z "$dir" ] || [ ! -d "$dir" ]; then
    dir="$HOME/.config/mc"
fi
if [ ! -d "$dir" ] && [ -d "$HOME/.mc" ]; then
    dir="$HOME/.mc"
fi
mkdir -p "$dir"
ini="$dir/ini"
touch "$ini"

if grep -q '^use_internal_edit[[:space:]]*=' "$ini"; then
    cp "$ini" "$ini.bak"
    sed 's/^use_internal_edit[[:space:]]*=.*/use_internal_edit=0/' "$ini" > "$ini.tmp"
    mv "$ini.tmp" "$ini"
elif grep -q '^\[Misc\]' "$ini"; then
    cp "$ini" "$ini.bak"
    awk 'BEGIN { done = 0 }
         /^\[Misc\]/ { print; if (!done) { print "use_internal_edit=0"; done = 1 }; next }
         { print }' "$ini" > "$ini.tmp"
    mv "$ini.tmp" "$ini"
else
    printf '\n[Misc]\nuse_internal_edit=0\n' >> "$ini"
fi

rc="$HOME/.bashrc"
touch "$rc"
if ! grep -qF 'export EDITOR=br4' "$rc"; then
    printf '\nexport EDITOR=br4\n' >> "$rc"
fi

echo "mc ini:   $ini  (use_internal_edit=0)"
echo "bashrc:   $rc  (export EDITOR=br4)"
echo "restart mc; F4 opens br4, F3 stays the internal viewer"
