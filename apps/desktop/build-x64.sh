#!/usr/bin/env bash
# Build the desktop page host for Windows x64 from Blood's emitted MSVC-targeted IR.
# Usage: apps/desktop/build-x64.sh IR_DIR OUT_EXE
# A copy of packaging/windows/build-x64.sh without the command line's self-updater and version details.
# LTO=thin turns link-time optimization on: Blood leaves one-line accessors of other files as real calls, even
# @inline(always) ones, and only the linker can see through them. The link takes longer, so it is for releases.
# PROFILE=FILE optimizes for what the engine did while profile.sh watched it. engine.profdata.xz here is such a
# recording, of 23a4d71 with Clang 18: a function that has changed since is built as without it.
set -euo pipefail
ir=${1:?IR directory}; out=$(realpath -m "${2:?output .exe}")
[ -d "$ir" ] && [ -f "$ir/MANIFEST.txt" ] || { echo "missing IR manifest: $ir" >&2; exit 2; }
grep -qx 'target: x86_64-pc-windows-msvc' "$ir/MANIFEST.txt" || { echo "IR target is not x86_64-pc-windows-msvc" >&2; exit 2; }
root=$(cd "$(dirname "$0")/../.." && pwd)
: "${CC:=clang}"; : "${JOBS:=8}"; lto=${LTO:-}; profile=${PROFILE:+$(realpath "$PROFILE")}
trip=x86_64-w64-mingw32
gcc_lib=$("$trip-gcc" -print-libgcc-file-name); gcc_dir=$(dirname "$gcc_lib")
syslib=/usr/x86_64-w64-mingw32/lib
cd "$ir"
obj=$(mktemp -d "${TMPDIR:-/tmp}/blood-win-obj.XXXXXX")
trap 'rm -rf "$obj"' EXIT
case "$profile" in *.xz) xz -dc "$profile" > "$obj/engine.profdata"; profile=$obj/engine.profdata;; esac
cflags=$(sed -n 's/^cflags: //p' MANIFEST.txt)
linking=()
[ -z "$profile" ] || cflags="$cflags -fprofile-use=$profile -Wno-profile-instr-out-of-date -Wno-profile-instr-unprofiled -Wno-backend-plugin"
if [ -n "$lto" ]; then
  # The code is made while linking, so the linker needs the processor too.
  cpu=$(grep -o -- '-march=[^ ]*' <<<"$cflags" | head -1 || true)
  cflags="$cflags -flto=$lto"
  linking=("-flto=$lto" -Wl,-Xlink=-opt:lldlto=3 ${cpu:+"-Wl,-mllvm,-mcpu=${cpu#-march=}"})
fi
mapfile -t shards < <(sed -n 's/^\([0-9][0-9][0-9][0-9]-[^ ]*\.ll\) [0-9].*/\1/p' MANIFEST.txt)
export CC cflags obj
printf '%s\0' "${shards[@]}" | xargs -0 -r -n1 -P "$JOBS" sh -c 'set -f; exec "$CC" -c $cflags "$1" -o "$obj/$1.o"' sh
# Compile the generated native sources using their manifest flags. For this target, Clang also asks the linker for the
# MSVC libraries of the C runtime, such as oldnames, which MinGW lacks. The link below names its libraries itself.
flags="-O3 -fms-runtime-lib=dll --target=x86_64-pc-windows-msvc"
while IFS= read -r line; do
  case "$line" in
    'native-cflags: '*) flags=${line#native-cflags: };;
    'native-src: '*) src=${line#native-src: }; src=${src%% *}; "$CC" -c $flags -fms-omit-default-lib "$src" -o "$obj/native-${src##*/}.o";;
  esac
done < MANIFEST.txt
"$root/apps/desktop/compile-c.sh" "$obj"
"$trip-gcc" -c "$root/packaging/windows/stack-probe.S" -o "$obj/stack-probe.o"
"$trip-gcc" -O2 -c "$root/packaging/windows/roots.c" -o "$obj/roots.o"
"$trip-gcc" -c "$root/packaging/windows/fltused.c" -o "$obj/fltused.o"
"$trip-gcc" -O2 -c "$root/apps/desktop/priority.c" -o "$obj/priority.o"
"$trip-gcc" -O2 -c "$root/apps/desktop/keep.c" -o "$obj/keep.o"
"$trip-gcc" -O2 -c "$root/apps/desktop/load.c" -o "$obj/load.o"
"$trip-gcc" -O2 -c "$root/apps/desktop/rest.c" -o "$obj/rest.o"
for c in sandbox sandbox_probe media media_decode media_sound media_screen media_lock; do "$trip-gcc" -O2 -c "$root/apps/desktop/$c.c" -o "$obj/$c.o"; done
"$trip-gcc" -O2 -c "$root/apps/desktop/pack.c" -o "$obj/pack.o"
"$CC" --target=x86_64-w64-windows-gnu -fuse-ld=lld -O3 -Wl,--stack,8388608 -Wl,-Xlink=-force:multipleres "${linking[@]}" -static -o "$out" \
  "$obj"/*.o blood0.res -L"$gcc_dir" -L"$syslib" \
  -lmingw32 -lgcc -lmingwex -lsynchronization -lbcrypt -lws2_32 -lcrypt32 -ladvapi32 -lmfuuid -lole32 -lucrt -lmsvcrt -lkernel32
