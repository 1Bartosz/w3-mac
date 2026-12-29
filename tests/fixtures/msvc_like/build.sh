#!/bin/sh
# Build the MSVC-ABI test image for tools/pe_survey.py without Windows or a CRT.
# Needs Homebrew's llvm (clang-cl) and lld (lld-link).
# Usage: build.sh <out dir>   -> <out dir>/msvc_like.exe, rtstub.dll, main.obj
set -eu
here=$(cd "$(dirname "$0")" && pwd)
out=${1:?usage: build.sh <out dir>}
mkdir -p "$out"
CLANG_CL=${CLANG_CL:-/opt/homebrew/opt/llvm/bin/clang-cl}
LLD_LINK=${LLD_LINK:-/opt/homebrew/bin/lld-link}
CFLAGS="--target=x86_64-pc-windows-msvc /nologo /c /O1 /GS- /Zl"

$CLANG_CL $CFLAGS /Fo"$out/rtstub.obj" -- "$here/rtstub.c"
$LLD_LINK /nologo /dll /noentry /nodefaultlib /machine:x64 \
    /out:"$out/rtstub.dll" /implib:"$out/rtstub.lib" "$out/rtstub.obj"

$CLANG_CL $CFLAGS /GR /EHsc /guard:cf /Fo"$out/main.obj" -- "$here/main.cpp"
$LLD_LINK /nologo /nodefaultlib /machine:x64 /subsystem:console /entry:mainCRTStartup \
    /guard:cf,nolongjmp /dynamicbase /highentropyva \
    '/alternatename:??_7type_info@@6B@=fake_type_info_vft' \
    /map:"$out/msvc_like.map" /out:"$out/msvc_like.exe" "$out/main.obj" "$out/rtstub.lib"
