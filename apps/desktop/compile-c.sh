#!/usr/bin/env bash
# Compile every C file of this folder for Windows x64. On its own it finds a missing constant or header in seconds.
# Usage: apps/desktop/compile-c.sh [OBJECT_DIR]
# With no folder it only checks, and then also checks pkg/jsjit/kernel.c if the page host uses it. In a build the
# compiler's manifest names that one.
set -euo pipefail
root=$(cd "$(dirname "$0")/../.." && pwd)
trip=x86_64-w64-mingw32
status=0
if [ -n "${1:-}" ]; then
  out=$1
else
  out=$(mktemp -d); trap 'rm -rf "$out"' EXIT
  if grep -q '"jsjit"' "$root/pkg/pagehost/package.blood"; then
    "${CC:-clang}" -c -O3 -fms-runtime-lib=dll --target=x86_64-pc-windows-msvc -fms-omit-default-lib \
      "$root/pkg/jsjit/kernel.c" -o "$out/kernel.o" || status=1
  fi
fi
for c in "$root"/apps/desktop/*.c; do
  name=$(basename "$c" .c)
  "$trip-gcc" -O2 -c "$c" -o "$out/$name.o" || status=1
done
exit "$status"
