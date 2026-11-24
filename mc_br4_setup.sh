#!/bin/sh
# mc_br4_setup.sh — make br4 the external editor of Midnight Commander:
#   use_internal_edit=false  in the mc ini ([Midnight-Commander])
#   export EDITOR=br4        in the rc file of the login shell
# Idempotent. Close every mc instance first: mc rewrites the ini on exit.
set -eu

if ! command -v br4 >/dev/null 2>&1; then
    echo "warning: br4 is not in PATH (./install.sh puts it into ~/.local/bin)"
fi

# mc -F prints the user config directory under "[User data]".
dir=""
if command -v mc >/dev/null 2>&1; then
    dir=$(mc -F 2>/dev/null | awk '
        /^\[User data\]/ { user = 1; next }
        user && /Config directory:/ {
            sub(/^.*Config directory:[ \t]*/, "")
            sub(/[ \t\r]+$/, "")
            sub(/\/+$/, "")
            print
            exit
        }')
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

# The option lives in [Midnight-Commander]; [Misc] is a different section
# (codepages and formats) and never applies here.
if grep -q '^use_internal_edit[[:space:]]*=' "$ini"; then
    cp "$ini" "$ini.bak"
    sed 's/^use_internal_edit[[:space:]]*=.*/use_internal_edit=false/' \
        "$ini" > "$ini.tmp"
    mv "$ini.tmp" "$ini"
elif grep -q '^\[Midnight-Commander\]' "$ini"; then
    cp "$ini" "$ini.bak"
    awk 'BEGIN { done = 0 }
         /^\[Midnight-Commander\]/ {
             print
             if (!done) { print "use_internal_edit=false"; done = 1 }
             next
         }
         { print }' "$ini" > "$ini.tmp"
    mv "$ini.tmp" "$ini"
else
    printf '\n[Midnight-Commander]\nuse_internal_edit=false\n' >> "$ini"
fi

case "${SHELL:-}" in
*zsh) rc="$HOME/.zshrc" ;;
*bash) rc="$HOME/.bashrc" ;;
*) rc="$HOME/.profile" ;;
esac
touch "$rc"
if ! grep -qF 'export EDITOR=br4' "$rc"; then
    printf '\nexport EDITOR=br4\n' >> "$rc"
fi

echo "mc ini:   $ini  (use_internal_edit=false)"
echo "shell rc: $rc  (export EDITOR=br4)"
echo "restart the terminal and mc; F4 opens br4, F3 stays internal"
