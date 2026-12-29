#!/bin/sh
# Builds cs_bench on the native Mullion.
# Usage: gfx/bench/build.sh <Mullion source> <Mullion build directory> <output directory>
set -eu
[ $# = 3 ] || { sed -n 2,3p "$0"; exit 2; }
here=$(cd "$(dirname "$0")" && pwd)
src=$1 lib=$2/src out=$3
mkdir -p "$out"
include="-I$src/include/native/windows -I$src/include/native/mingw14 -I$src/include/native/directx"
set -- d3d12/d3d12core dxgi/dxgi nativemetal/winemetal win32/w3win32
for l; do set -- "$@" "$lib/$l.dylib" "-Wl,-rpath,$lib/$(dirname "$l")"; shift; done
clang -fobjc-arc -O2 -Wall -c "$here/capture.m" -o "$out/capture.o"
clang -std=gnu17 -O2 -Wall -Wno-unknown-pragmas $include "$here/cs_bench.c" "$out/capture.o" "$@" \
  -framework Foundation -framework Metal -o "$out/cs_bench"
