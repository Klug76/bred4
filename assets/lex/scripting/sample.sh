#!/bin/bash
# Shell sample for manual review

set -euo pipefail
name="${1:-world}"
count=0

greet() {
    local who=$1
    echo "Hello, $who!"
    printf 'count=%d\n' "$count"
}

for item in alpha beta gamma; do
    count=$((count + 1))
    greet "$item"
done

case "$name" in
    world|earth) echo "default name" ;;
    *) echo "custom: $name" ;;
esac

cat <<EOF
name=$name
count=$count
EOF
