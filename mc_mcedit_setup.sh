#!/bin/sh
# mc_mcedit_setup.sh — revert Midnight Commander to the built-in editor:
#   use_internal_edit=true  in the mc ini ([Midnight-Commander])
# The rc files are left alone (EDITOR=br4 is still useful for git etc.);
# pass --clean-rc to drop the lines this project added there.
# Idempotent. Close every mc instance first: mc rewrites the ini on exit.
set -eu

clean_rc=0
for arg in "$@"; do
    case "$arg" in
    --clean-rc) clean_rc=1 ;;
    *) echo "usage: $0 [--clean-rc]" >&2; exit 2 ;;
    esac
done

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

# Keep the first backup and replace the content in place, so mode, owner and
# a symlink target survive a re-run.
backup_ini() {
    [ -f "$ini.bak" ] || cp -p "$ini" "$ini.bak"
}
install_ini() {
    backup_ini
    cat "$ini.tmp" > "$ini"
    rm -f "$ini.tmp"
}

# The option lives in [Midnight-Commander]; [Misc] is a different section.
if grep -q '^use_internal_edit[[:space:]]*=.*true' "$ini"; then
    echo "already internal: $ini"
elif grep -q '^use_internal_edit[[:space:]]*=' "$ini"; then
    sed 's/^use_internal_edit[[:space:]]*=.*/use_internal_edit=true/' \
        "$ini" > "$ini.tmp"
    install_ini
    echo "mc ini: $ini  (use_internal_edit=true)"
elif grep -q '^\[Midnight-Commander\]' "$ini"; then
    awk 'BEGIN { done = 0 }
         /^\[Midnight-Commander\]/ {
             print
             if (!done) { print "use_internal_edit=true"; done = 1 }
             next
         }
         { print }' "$ini" > "$ini.tmp"
    install_ini
    echo "mc ini: $ini  (use_internal_edit=true, inserted)"
else
    backup_ini
    printf '\n[Midnight-Commander]\nuse_internal_edit=true\n' >> "$ini"
    echo "mc ini: $ini  (use_internal_edit=true, new section)"
fi

if [ "$clean_rc" -eq 1 ]; then
    for rc in "$HOME/.bashrc" "$HOME/.bash_profile" "$HOME/.bash_login" \
              "$HOME/.profile" "$HOME/.zshrc"; do
        [ -f "$rc" ] || continue
        if grep -qF -e 'export EDITOR=br4' \
                     -e 'export PATH="$HOME/.local/bin:$PATH"' "$rc"; then
            [ -f "$rc.bak" ] || cp -p "$rc" "$rc.bak"
            # exact-line removal: an export such as EDITOR=br4vim stays
            grep -vxF -e 'export EDITOR=br4' \
                      -e 'export PATH="$HOME/.local/bin:$PATH"' "$rc" \
                > "$rc.tmp"
            cat "$rc.tmp" > "$rc"
            rm -f "$rc.tmp"
            echo "rc: $rc  (br4 lines removed, backup $rc.bak)"
        fi
    done
fi

echo "restart mc: F4 opens the built-in editor again (F3 was never changed)"
