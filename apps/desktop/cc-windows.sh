#!/usr/bin/env bash
# Temporary experiment: the compiler's linker for Windows, with MinGW's libraries.
echo "CC $*" | cut -c1-600 >> "$CC_LOG"
for a in "$@"; do case "$a" in -c|-S|-E|--version|-v|-print*|-dump*|-###) exec clang "$@";; esac; done
args=(); out=a.exe; next=
flat=(); for a in "$@"; do case "$a" in @*) echo "RSP $(head -c 1500 "${a#@}")" >> "$CC_LOG"; mapfile -t l < <(xargs -n1 printf '%s\n' < "${a#@}"); flat+=("${l[@]}");; *) flat+=("$a");; esac; done
for a in "${flat[@]}"; do
  if [ -n "$next" ]; then out=$a; next=; continue; fi
  case "$a" in -o) next=1;; -*) ;; *.lib) ;; *) args+=("$a");; esac
done
echo "LINK $out from ${#args[@]} inputs" >> "$CC_LOG"
root=$(cd "$(dirname "$0")/../.." && pwd); trip=x86_64-w64-mingw32
obj=$(mktemp -d); "$root/apps/desktop/compile-c.sh" "$obj"
"$trip-gcc" -c "$root/packaging/windows/stack-probe.S" -o "$obj/stack-probe.o"
"$trip-gcc" -O2 -c "$root/packaging/windows/roots.c" -o "$obj/roots.o"
"$trip-gcc" -c "$root/packaging/windows/fltused.c" -o "$obj/fltused.o"
exec clang --target=x86_64-w64-windows-gnu -fuse-ld=lld -O3 -Wl,--stack,8388608 -Wl,-Xlink=-force:multipleres -static -o "$out" \
  "${args[@]}" "$obj"/*.o -L"$(dirname "$($trip-gcc -print-libgcc-file-name)")" -L/usr/x86_64-w64-mingw32/lib \
  -lmingw32 -lgcc -lmingwex -lsynchronization -lbcrypt -lws2_32 -lcrypt32 -ladvapi32 -lucrt -lmsvcrt -lkernel32
