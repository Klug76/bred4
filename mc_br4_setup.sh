#!/bin/sh
# mc_br4_setup.sh — make br4 the external editor of Midnight Commander:
#   use_internal_edit=false  in the mc ini ([Midnight-Commander])
#   export EDITOR=br4        in the startup files of the login shell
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

append_line() {
    target=$1
    line=$2
    touch "$target"
    if ! grep -qF "$line" "$target"; then
        printf '\nexport %s\n' "$line" >> "$target"
    fi
}

# Interactive shells read .bashrc/.zshrc; login shells (SSH) read
# .bash_profile, then .bash_login, then .profile — both paths must carry
# the export, or mc started from a login shell keeps falling back to vi.
rcs=""
case "${SHELL:-}" in
*zsh)
    rcs="$HOME/.zshrc"
    ;;
*bash)
    rcs="$HOME/.bashrc"
    if [ -f "$HOME/.bash_profile" ]; then
        rcs="$rcs $HOME/.bash_profile"
    elif [ -f "$HOME/.profile" ]; then
        rcs="$rcs $HOME/.profile"
    else
        rcs="$rcs $HOME/.bash_profile"
    fi
    ;;
*)
    rcs="$HOME/.profile"
    ;;
esac

for rc in $rcs; do
    if [ -x "$HOME/.local/bin/br4" ] && ! command -v br4 >/dev/null 2>&1; then
        append_line "$rc" 'PATH="$HOME/.local/bin:$PATH"'
    fi
    append_line "$rc" 'EDITOR=br4'
done

echo "mc ini:   $ini  (use_internal_edit=false)"
for rc in $rcs; do
    echo "shell rc: $rc  (export EDITOR=br4)"
done
echo "open a NEW terminal and restart mc; F4 opens br4, F3 stays internal"
echo "diagnose with: sh check_mc_setup.sh"
