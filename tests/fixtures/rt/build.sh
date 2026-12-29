#!/bin/sh
# Build the runtime test program without Windows or a CRT (see rt.c, expected.txt).
# Needs Homebrew's llvm (clang-cl, llvm-lib) and lld (lld-link).
# Usage: build.sh <out dir>   -> <out dir>/rt.exe, w3test.dll, win.exe (+ .obj, .lib, .map)
# The binaries go to ~/w3-work, never into the repository.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
out=${1:?usage: build.sh <out dir>}
mkdir -p "$out"
LLVM=${LLVM:-/opt/homebrew/opt/llvm/bin}
CLANG_CL=${CLANG_CL:-$LLVM/clang-cl}
LLVM_LIB=${LLVM_LIB:-$LLVM/llvm-lib}
LLD_LINK=${LLD_LINK:-/opt/homebrew/bin/lld-link}
CFLAGS="--target=x86_64-pc-windows-msvc /nologo /c /O1 /GS- /Zl"

# kernel32.lib and winmm.lib from the .def files: real names, only what the programs call
$LLVM_LIB /nologo /machine:x64 /def:"$here/kernel32.def" /out:"$out/kernel32.lib"
$LLVM_LIB /nologo /machine:x64 /def:"$here/winmm.def" /out:"$out/winmm.lib"
$LLVM_LIB /nologo /machine:x64 /def:"$here/user32.def" /out:"$out/user32.lib"

$CLANG_CL $CFLAGS /Fo"$out/w3test.obj" -- "$here/w3test.c"
$LLD_LINK /nologo /Brepro /dll /noentry /nodefaultlib /machine:x64 /dynamicbase \
    /map:"$out/w3test.map" /out:"$out/w3test.dll" /implib:"$out/w3test.lib" "$out/w3test.obj"

$CLANG_CL $CFLAGS /Fo"$out/rt.obj" -- "$here/rt.c"
# The TLS callback and _tls_used are referenced by nothing in the code: keep them.
$LLD_LINK /nologo /Brepro /nodefaultlib /machine:x64 /subsystem:console /entry:entry \
    /dynamicbase /highentropyva /include:_tls_used /include:tls_callback_slot \
    /map:"$out/rt.map" /out:"$out/rt.exe" "$out/rt.obj" "$out/w3test.lib" "$out/kernel32.lib"

# win.exe: the w3win functions (stage 7)
$CLANG_CL $CFLAGS /Fo"$out/win.obj" -- "$here/win.c"
$LLD_LINK /nologo /Brepro /nodefaultlib /machine:x64 /subsystem:console /entry:entry \
    /dynamicbase /highentropyva /map:"$out/win.map" /out:"$out/win.exe" "$out/win.obj" "$out/kernel32.lib" "$out/winmm.lib" "$out/user32.lib"

# qpcsleep.exe: does QueryPerformanceCounter count system sleep; run by hand, not by a test
$CLANG_CL $CFLAGS /Fo"$out/qpcsleep.obj" -- "$here/qpcsleep.c"
$LLD_LINK /nologo /Brepro /nodefaultlib /machine:x64 /subsystem:console /entry:entry \
    /dynamicbase /highentropyva /map:"$out/qpcsleep.map" /out:"$out/qpcsleep.exe" "$out/qpcsleep.obj" "$out/kernel32.lib"
