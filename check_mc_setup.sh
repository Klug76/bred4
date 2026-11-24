#!/bin/sh
# check_mc_setup.sh — diagnose why Midnight Commander opens vi instead of br4.
# Read-only: nothing here changes your config.
set -u

echo "== environment"
echo "SHELL  = ${SHELL:-<unset>}"
echo "EDITOR = ${EDITOR:-<unset>}"
if command -v br4 >/dev/null 2>&1; then
    echo "br4    = $(command -v br4)"
else
    echo "br4    = NOT in PATH"
fi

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
        echo "use_internal_edit:"
        awk '/^\[/ { sec = $0 } /^use_internal_edit/ { print "  " sec " " $0 }' \
            "$mcdir/ini"
        [ -n "$(awk '/^use_internal_edit/' "$mcdir/ini")" ] \
            || echo "  <key absent>"
    else
        echo "  ini not found"
    fi
    if pgrep -x mc >/dev/null 2>&1; then
        echo "NOTE: an mc process is running; it keeps the env it started with"
    fi
else
    echo "mc not installed"
fi

echo
echo "== rc files with EDITOR=br4"
for f in "$HOME/.bashrc" "$HOME/.bash_profile" "$HOME/.profile" "$HOME/.zshrc"; do
    if [ -f "$f" ]; then
        line=$(grep -n "EDITOR=br4" "$f" 2>/dev/null | head -1)
        if [ -n "$line" ]; then echo "  $f: $line"
        else echo "  $f: no EDITOR=br4"; fi
    else
        echo "  $f: absent"
    fi
done

echo
echo "== what a fresh shell would see"
if command -v bash >/dev/null 2>&1; then
    printf "  login bash      : "
    bash -lc 'printf "%s | %s\n" "${EDITOR:-unset}" "$(command -v br4 || echo br4-missing)"' 2>/dev/null
    printf "  interactive bash: "
    bash -ic 'printf "%s | %s\n" "${EDITOR:-unset}" "$(command -v br4 || echo br4-missing)"' 2>/dev/null
fi

echo
echo "== verdict hints"
if ! command -v br4 >/dev/null 2>&1; then
    echo "  br4 not in PATH: run ./install.sh and add ~/.local/bin to PATH."
fi
if [ -z "${EDITOR:-}" ]; then
    echo "  EDITOR is unset in this shell: mc falls back to vi."
    echo "  On login shells (SSH/CentOS) the export must be in ~/.bash_profile."
fi
echo "  After fixing: open a NEW terminal, restart mc (F4)."
