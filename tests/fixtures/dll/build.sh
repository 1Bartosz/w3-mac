#!/bin/sh
# Build two.exe and guest.dll without Windows or a CRT (see two.c). Needs Homebrew's llvm and lld.
# Usage: build.sh <out dir>. The binaries go to ~/w3-work, never into the repository.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
out=${1:?usage: build.sh <out dir>}
mkdir -p "$out"
LLVM=${LLVM:-/opt/homebrew/opt/llvm/bin}
LLD_LINK=${LLD_LINK:-/opt/homebrew/bin/lld-link}
CFLAGS="--target=x86_64-pc-windows-msvc /nologo /c /O1 /GS- /Zl"
LFLAGS="/nologo /Brepro /nodefaultlib /machine:x64 /dynamicbase /include:_tls_used /include:tls_callback_slot"

"$LLVM/llvm-lib" /nologo /machine:x64 /def:"$here/kernel32.def" /out:"$out/kernel32.lib"
"$LLVM/clang-cl" $CFLAGS /Fo"$out/guest.obj" -- "$here/guest.c"
"$LLD_LINK" $LFLAGS /dll /entry:DllMain /out:"$out/guest.dll" /implib:"$out/guest.lib" "$out/guest.obj" "$out/kernel32.lib"
"$LLVM/clang-cl" $CFLAGS /Fo"$out/two.obj" -- "$here/two.c"
"$LLVM/clang" --target=x86_64-pc-windows-msvc -c "$here/frame.s" -o "$out/frame.obj"
"$LLD_LINK" $LFLAGS /highentropyva /subsystem:console /entry:entry /out:"$out/two.exe" \
    "$out/two.obj" "$out/frame.obj" "$out/guest.lib" "$out/kernel32.lib"
