# Building

Tried on a MacBook Pro M5 with macOS 27.3 and Xcode 27.3. Everything made from the game goes to `~/w3-work`, outside the
repository. Below, `GAME` is the folder of the installed game, the one with `bin` and `content`.

## 1. Tools

Xcode, then with Homebrew:

```bash
brew install uv cmake ninja meson
```

The tests also want `llvm`, `lld` and `mingw-w64`. The versions used here: LLVM 23.1.7, meson 1.12.1, ninja 1.13.0.

## 2. LLVM 15 for Mullion

Take the sources of LLVM 15.0.7 (`llvm-15.0.7.src.tar.xz` and `cmake-15.0.7.src.tar.xz` of the release `llvmorg-15.0.7`), unpack
both to one folder and rename `cmake-15.0.7.src` to `cmake`. In that folder:

```bash
cmake -B llvm-build -S llvm-15.0.7.src -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_POLICY_VERSION_MINIMUM=3.5 -DCMAKE_INSTALL_PREFIX=$HOME/w3-work/llvm15 \
  -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET=15.0 -DLLVM_HOST_TRIPLE=arm64-apple-darwin \
  -DLLVM_ENABLE_ASSERTIONS=On -DLLVM_ENABLE_ZSTD=Off -DLLVM_TARGETS_TO_BUILD="" -DLLVM_BUILD_TOOLS=Off \
  -DLLVM_INCLUDE_TESTS=Off -DLLVM_INCLUDE_BENCHMARKS=Off -DLLVM_INCLUDE_EXAMPLES=Off
cmake --build llvm-build && cmake --install llvm-build
```

## 3. Mullion

Our version is the branch `w3-native-next` of [1Bartosz/mullion](https://github.com/1Bartosz/mullion/tree/w3-native-next);
this repository was built with commit `8e60abd3`.

```bash
mkdir -p ~/w3-work/mullion-next && cd ~/w3-work/mullion-next
git clone --branch w3-native-next https://github.com/1Bartosz/mullion src && cd src
git submodule update --init include/native/directx
MACOSX_DEPLOYMENT_TARGET=15.0 meson setup ../build --buildtype release -Dnative_llvm_path=$HOME/w3-work/llvm15 \
  -Denable_d3d11=false -Denable_d3d12=true -Dwine_builtin_dll=false
ninja -C ../build
```

`MACOSX_DEPLOYMENT_TARGET` matters only for an application meant for an older macOS than yours. The game itself needs macOS 26.4
(`NEEDS` in `recomp/build.py`): without Metal's placement sparse resources Mullion has no feature level 12_0.

## 4. The port

In this repository:

```bash
uv run recomp/generate.py "$GAME/bin/x64_dx12/witcher3.exe" --survey survey --name w3-pc-5.02 \
  --module "$GAME/bin/x64_dx12/PhysX3Common_x64.dll=w3-physx-5.02" --mullion ~/w3-work/mullion-next
```

It writes to `~/w3-work/gen/<SHA-256 of the exe>/`. The next build compiles only what changed.

## 5. Start

```bash
PORT=~/w3-work/gen/6d0d60127b4fdd9b06d7f4027350bcb2386c1d4b3369424bb41b5510ed5fa534
$PORT/w3run-proto "$GAME/bin/x64_dx12/witcher3.exe"
```

Saves and settings live in `~/Library/Application Support/w3`; `--data-dir` picks another folder. A line that starts
with `[RED] ` says that something is missing or wrong.

With empty settings the game takes the full resolution of the screen, which is a lot: pick a smaller one, or "Smooth".

## As an application

```bash
uv run tools/app.py $PORT --mullion ~/w3-work/mullion-next --out ~/Applications/"Witcher 3.app"
```

The first start asks for the game's folder. The application holds code made from your exe: it is for your own Macs only.

## The installer

`tools/installer.py` makes an application that builds the port on a Mac without Xcode, Homebrew and Python, from the
user's own copy of the game. It has no game code in it. It needs Mullion built for macOS 15 as above, a
[python-build-standalone](https://github.com/astral-sh/python-build-standalone) 3.12, and clang and lld built with few
dependencies; from the sources of LLVM 23.1.7:

```bash
cmake -G Ninja -S llvm -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_DEPLOYMENT_TARGET=15.0 -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DCMAKE_C_FLAGS="-ffile-prefix-map=$PWD=/llvm" -DCMAKE_CXX_FLAGS="-ffile-prefix-map=$PWD=/llvm" -DCMAKE_INSTALL_PREFIX=/llvm \
  -DLLVM_ENABLE_PROJECTS="clang;lld" -DLLVM_TARGETS_TO_BUILD=AArch64 -DLLVM_DEFAULT_TARGET_TRIPLE=arm64-apple-macos15.0 \
  -DLLVM_ENABLE_ZLIB=OFF -DLLVM_ENABLE_ZSTD=OFF -DLLVM_ENABLE_LIBXML2=OFF -DLLVM_ENABLE_LIBEDIT=OFF -DLLVM_ENABLE_CURL=OFF \
  -DLLVM_ENABLE_FFI=OFF -DLLVM_INCLUDE_TESTS=OFF -DCLANG_ENABLE_STATIC_ANALYZER=OFF
ninja -C build clang lld clang-resource-headers
```

Put `clang`, `lld` (as `ld64.lld`), `lib/clang` and `LICENSE.TXT` in one folder with `bin` and `lib`, and give it as `--llvm`:

```bash
uv run tools/installer.py $PORT --mullion ~/w3-work/mullion-next --llvm <that folder> --python <python-build-standalone> \
  --survey survey --dll 89b0067b6e85fcf02c89cdeeb3de21a5fcbb8598e38e5b7e2655f316a6074091 --out "Witcher 3 Installer.app" --dmg
```

It refuses to finish when a part asks for a newer macOS than 15 or has the path of your home folder in it, and to begin when
`installer/NOTICES.md` names another commit of Mullion.

## The survey of another build

Another build of the exe has other addresses. Making `survey/` for it takes [Ghidra](https://ghidra-sre.org) 12.2:
`tools/pe_seeds.py`, import without analysis, `tools/ghidra/run_staged.sh`, `tools/ghidra/run_export.sh`,
`tools/f2_compare.py --entries`, `tools/jump_tables.py --close --bodies`; then `tools/port_overrides.py` carries over the
facts of `recomp/overrides`. Each tool says at its top how to call it.
