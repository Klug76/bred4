#!/bin/sh
# check_mc_setup.sh — diagnose why Midnight Commander opens vi instead of br4.
# Read-only: nothing here changes your config.
set -u

echo "== environment (this shell)"
echo "SHELL  = ${SHELL:-<unset>}"
echo "EDITOR = ${EDITOR:-<unset>}"
if command -v br4 >/dev/null 2>&1; then
    echo "br4    = $(command -v br4)"
else
    echo "br4    = NOT in PATH"
fi
echo "mc     = $(command -v mc 2>/dev/null || echo '<not installed>')"

echo
echo "== mc"
if command -v mc >/dev/null 2>&1; then
    mc --version 2>/dev/null | head -1
    mcdir=$(mc -F 2>/dev/null | awk '
        /^\[User data\]/ { u = 1; next }
        u && /Config directory:/ {
            sub(/^.*Config directory:[ \t]*/, ""); sub(/[ \t\r]+$/, "")
            sub(/\/+$/, ""); print; exit
        }')
    echo "config dir = ${mcdir:-<unknown>}"
    if [ -n "$mcdir" ] && [ -f "$mcdir/ini" ]; then
        awk '/^\[/ { sec = $0 } /^use_internal_edit/ { print "  " sec " " $0 }' \
            "$mcdir/ini"
        [ -n "$(awk '/^use_internal_edit/' "$mcdir/ini")" ] \
            || echo "  <key absent>"
    else
        echo "  ini not found"
    fi
fi

echo
echo "== EDITOR lines in the startup files"
for f in "$HOME/.bashrc" "$HOME/.bash_profile" "$HOME/.bash_login" \
         "$HOME/.profile" "$HOME/.zshrc" \
         /etc/profile /etc/bashrc /etc/profile.d/*.sh; do
    [ -f "$f" ] || continue
    hits=$(grep -n "EDITOR" "$f" 2>/dev/null)
    [ -n "$hits" ] && echo "  $f:" && echo "$hits" | sed 's/^/    /'
done

echo
echo "== what fresh shells see"
fresh_ok=0
if command -v bash >/dev/null 2>&1; then
    login_view=$(bash -lc 'printf "%s | %s" "${EDITOR:-unset}" "$(command -v br4 || echo br4-missing)"' 2>/dev/null)
    inter_view=$(bash -ic 'printf "%s | %s" "${EDITOR:-unset}" "$(command -v br4 || echo br4-missing)"' 2>/dev/null)
    echo "  login bash      : $login_view"
    echo "  interactive bash: $inter_view"
    case "$login_view" in br4*) fresh_ok=1 ;; esac
    case "$inter_view" in br4*) fresh_ok=1 ;; esac
fi

echo
echo "== running mc instances"
found=0
for pid in $(pgrep -x mc 2>/dev/null); do
    found=1
    if [ -r "/proc/$pid/cmdline" ]; then
        echo "  pid $pid: $(tr '\0' ' ' < "/proc/$pid/cmdline" 2>/dev/null)"
    else
        echo "  pid $pid"
    fi
    if [ -r "/proc/$pid/environ" ]; then
        envline=$(tr '\0' '\n' < "/proc/$pid/environ" | grep -E '^(EDITOR|PATH)=' )
        if [ -n "$envline" ]; then
            echo "$envline" | sed 's/^/    /'
        else
            echo "    <no EDITOR in its environment>"
        fi
    else
        echo "    (no /proc on this system: environment not readable)"
    fi
done
[ "$found" -eq 0 ] && echo "  none"

echo
echo "== verdict hints"
if ! command -v br4 >/dev/null 2>&1; then
    echo "  br4 not in PATH: run ./install.sh and add ~/.local/bin to PATH."
fi
if [ -z "${EDITOR:-}" ] && [ "$fresh_ok" -eq 1 ]; then
    echo "  THIS shell has no EDITOR while fresh shells do: it started"
    echo "  before the rc change (or it is a long-lived tmux/screen session)."
    echo "  An mc started from here inherits the empty EDITOR and runs vi."
    echo "  Fix now:   export EDITOR=br4     (then start mc from this shell)"
    echo "  Permanent: exec bash -l  or open a NEW terminal (tmux: restart it)"
fi
if [ "$found" -eq 1 ]; then
    echo "  An mc is running now: it keeps the environment it started with."
fi
echo "  After fixing: start mc from a shell where EDITOR=br4, then F4."
