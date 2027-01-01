#!/usr/bin/env bash
# What the engine does on our training pages, for a build that is optimized for it (PROFILE in build-x64.sh).
# Usage: apps/desktop/profile.sh IR_DIR OUT.profdata
# IR_DIR is the page host compiled for this Linux: blood build pagehost.main --emit-ir -o IR_DIR. Its code is the same
# as for Windows except where it talks to the system, and the compiler matches functions by name and shape.
# Needs the pinned scripts of bench/js/run.py --fetch, Node, and the profile runtime of the same Clang.
set -euo pipefail
ir=$(realpath "${1:?IR directory}"); out=$(realpath -m "${2:?output .profdata}")
root=$(cd "$(dirname "$0")/../.." && pwd)
: "${CC:=clang}"; : "${JOBS:=4}"
merge=$(command -v "llvm-profdata-$("$CC" -dumpversion | cut -d. -f1)" || command -v llvm-profdata)
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp/obj" "$tmp/raw"
export CC tmp cflags="$(sed -n 's/^cflags: //p' "$ir/MANIFEST.txt") -fprofile-generate"
cd "$ir"
sed -n 's/^\([0-9][0-9][0-9][0-9]-[^ ]*\.ll\) [0-9].*/\1/p' MANIFEST.txt |
  xargs -n1 -P "$JOBS" sh -c 'set -f; exec "$CC" -c $cflags "$1" -o "$tmp/obj/$1.o"' sh
flags=$(sed -n 's/^native-cflags: //p' MANIFEST.txt)
sed -n 's/^native-src: \([^ ]*\).*/\1/p' MANIFEST.txt | while read -r src; do
  "$CC" -c $flags "$src" -o "$tmp/obj/native-${src##*/}.o"
done
# Calls that only Windows has are never made here.
"$CC" -fuse-ld=lld -fprofile-generate -Wl,--unresolved-symbols=ignore-all -rdynamic -o "$tmp/pagehost" "$tmp"/obj/*.o -lm -lpthread -ldl
# The training script expects the command line program.
cat > "$tmp/browser" <<EOF
#!/bin/sh
"$tmp/pagehost" probe "\$2" "$tmp/\$\$.png" 2>/dev/null; code=\$?
rm -f "$tmp/\$\$.png"; echo '{}'; exit \$code
EOF
chmod +x "$tmp/browser"
cd "$root"
LLVM_PROFILE_FILE=$tmp/raw/%8m.profraw timeout 1500 node bench/pgo/train.mjs "$tmp/browser" --jobs "$JOBS"
"$merge" merge -o "$out" "$tmp/raw"
ls -l "$out"
