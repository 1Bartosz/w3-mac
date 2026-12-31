# What is inside, and its licences

An unofficial project, not connected with, or endorsed by, CD PROJEKT RED. The Witcher is a trademark of CD PROJEKT S.A.
Nothing here comes from the game's files: the installer needs your own copy, and makes the application on your Mac.

| Part | Where | Licence |
|---|---|---|
| Mullion, our version (graphics) | `Witcher 3.app/Contents/Frameworks`: `d3d12core`, `dxgi`, `winemetal`, `w3win32` | LGPL 2.1 or later: `Witcher 3.app/Contents/Resources/Mullion-*`. Source: https://github.com/1Bartosz/mullion, commit `8e60abd30791ceb30d6b8d2e9f7c08b123872af2` of the branch `w3-native-next`. The libraries are separate files; yours may take their place |
| LLVM 15.0.7, unchanged, linked into Mullion's `winemetal` | the same folder | Apache 2.0 with LLVM exceptions: `toolchain/LICENSE.TXT`, the same text. Source: https://github.com/llvm/llvm-project, tag `llvmorg-15.0.7` |
| DXBCParser, Copyright (c) Microsoft Corporation, in Mullion | the same folder | MIT: the terms are those in `Witcher 3.app/Contents/Resources/Mullion-dxmt-mit.txt`. Source: `libs/DXBCParser` of Mullion |
| LLVM, clang and lld 23.1.7, unchanged | `toolchain/bin`, `toolchain/lib/clang` | Apache 2.0 with LLVM exceptions: `toolchain/LICENSE.TXT`. Source: https://github.com/llvm/llvm-project, tag `llvmorg-23.1.7` |
| CPython 3.12, built by python-build-standalone | `python` | PSF: `python/lib/python3.12/LICENSE.txt`. It has OpenSSL (Apache 2.0), SQLite (public domain), libffi, expat, zlib, bzip2, xz and others; their licences: https://github.com/astral-sh/python-build-standalone |
| capstone 5 | `python/lib/python3.12/site-packages/capstone` | BSD: its `dist-info` folder beside it |
| pefile | `python/lib/python3.12/site-packages/pefile.py` | MIT: its `dist-info` folder beside it |

`port/survey`, `port/recomp/overrides` and `port/host/sigs` hold addresses of functions and signatures of imports, found
by analysis of the exe: numbers and names, no code and no data of the game.
