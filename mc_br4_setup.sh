#!/bin/sh
# mc_br4_setup.sh — make br4 the external editor of Midnight Commander:
#   use_internal_edit=false  in the mc ini ([Midnight-Commander])
#   export EDITOR=br4        in the startup files of the login shell
# Idempotent. Close every mc instance first: mc rewrites the ini on exit.
# Run it sourced ('. ./mc_br4_setup.sh') to also fix the CURRENT shell:
# a plain 'sh script' cannot export into its parent. Sourced mode is
# detected for bash and zsh; sourcing from a plain POSIX sh is not
# detected (run it as a script there).
sourced=0
if [ -n "${BASH_SOURCE:-}" ] && [ "${BASH_SOURCE[0]}" != "$0" ]; then
    sourced=1
fi
case "${ZSH_EVAL_CONTEXT:-}" in
*:file) sourced=1 ;;
esac
if [ "$sourced" -eq 1 ]; then
    set -u      # never leave -e behind in the caller's shell
else
    set -eu
fi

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

# Keep the first backup: re-runs must not overwrite the pristine copy. The
# final write replaces the content in place, so the file keeps its mode,
# owner and a symlink target (a plain mv would replace the inode).
backup_ini() {
    [ -f "$ini.bak" ] || cp -p "$ini" "$ini.bak"
}
install_ini() {
    backup_ini
    cat "$ini.tmp" > "$ini"
    rm -f "$ini.tmp"
}

# The option lives in [Midnight-Commander]; [Misc] is a different section
# (codepages and formats) and never applies here.
if grep -q '^use_internal_edit[[:space:]]*=' "$ini"; then
    sed 's/^use_internal_edit[[:space:]]*=.*/use_internal_edit=false/' \
        "$ini" > "$ini.tmp"
    install_ini
elif grep -q '^\[Midnight-Commander\]' "$ini"; then
    awk 'BEGIN { done = 0 }
         /^\[Midnight-Commander\]/ {
             print
             if (!done) { print "use_internal_edit=false"; done = 1 }
             next
         }
         { print }' "$ini" > "$ini.tmp"
    install_ini
else
    backup_ini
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

if [ "$sourced" -eq 1 ]; then
    export EDITOR=br4
    case ":$PATH:" in
    *":$HOME/.local/bin:"*) ;;
    *) [ -x "$HOME/.local/bin/br4" ] && export PATH="$HOME/.local/bin:$PATH" ;;
    esac
    echo "current shell: EDITOR=$EDITOR (mc started from here will use br4)"
else
    echo "current shell unchanged: a script cannot export into its parent."
    echo "  fix now : export EDITOR=br4"
    echo "  or next : . $0   (sourced mode exports into this shell)"
fi
echo "open a NEW terminal (or the fixed shell) and restart mc; F4 opens br4"
echo "diagnose with: sh check_mc_setup.sh"
