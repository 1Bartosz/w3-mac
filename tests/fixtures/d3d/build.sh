#!/bin/sh
# Builds d3d.exe (d3d.c) without Windows or a CRT. Needs Homebrew's mingw-w64 (its D3D12 headers).
# No jump tables and no vectorizer: the recompiler knows what MSVC writes there, not GCC.
# Usage: build.sh <out dir>. The binary goes to ~/w3-work, never into the repository.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
out=${1:?usage: build.sh <out dir>}
mkdir -p "$out"
python3 "$here/../../../gfx/triangle/shaders.py" "$out/shaders.h"
x86_64-w64-mingw32-dlltool -d "$here/ffx.def" -l "$out/libffx.a"
x86_64-w64-mingw32-gcc -std=gnu17 -O2 -w -ffreestanding -fno-builtin -fno-stack-protector -fno-jump-tables -fno-tree-vectorize -DWIDL_EXPLICIT_AGGREGATE_RETURNS \
    -D__USE_MINGW_ANSI_STDIO=0 -I"$out" "$here/d3d.c" -nostdlib -Wl,--no-insert-timestamp,--dynamicbase,--subsystem,console,-e,entry \
    -o "$out/d3d.exe" -lgcc "$out/libffx.a" -ld3d12 -ldxgi -luser32 -lkernel32
