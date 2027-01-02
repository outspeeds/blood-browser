#!/bin/sh
set -eu
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
cd "$(dirname "$0")"
clang -O2 -Wall -Werror kernel.c -o "$d/native"
"$d/native"
clang -O2 -DBB_NO_JIT kernel.c -o "$d/off"
"$d/off"
clang -O2 -DTEST_DENY kernel.c -o "$d/denied"
"$d/denied"
if [ "${OS-}" = Windows_NT ]; then
    clang -O2 -DTEST_OPT_OUT kernel.c -o "$d/opt-out"
    "$d/opt-out"
    clang -O2 -Wno-format maker.c -o "$d/maker"
    "$d/maker"
fi
