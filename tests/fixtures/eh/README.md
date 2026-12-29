# eh fixture

Exceptions as the game uses them, built by MSVC with its static CRT so the handlers
are the CRT's, as in witcher3.exe. See the header of `eh.cpp` for the modes.

- `eh_asm.s` (the C `__except` pattern of the game, by hand) is assembled on the Mac, since Windows
  has no GNU assembler: `llvm-mc -triple x86_64-pc-windows-msvc -filetype=obj -o eh_asm.obj eh_asm.s`
  (Homebrew LLVM 23.1.7 gives SHA-256 `3953d00ad1cecf85f4179dc4ad133542eb24bb92a25521f4f9f2e72c2fc18e8a`). Put `eh_asm.obj` in the build folder.
- Build on Windows, in a Developer Command Prompt (x64), in an empty folder:
  `<repo>\tests\fixtures\eh\build.cmd <repo>\tests\fixtures\eh\eh.cpp`.
  It writes `eh.exe`, `eh.map` and `expected-<mode>.txt`.
- The exe stays out of the repository (`~/w3-work/bin/eh-fixture/` on the Mac). This folder keeps
  its expected outputs (and `eh_c.c`, compiled as C); `recomp/overrides/<sha256>.toml` comes from the map:
  `python3 tools/overrides_from_map.py eh.exe eh.map`.
- `tests/test_eh.py` checks the SHA-256 of the exe against the one the outputs belong to.

Current build: cl 19.52.37029, eh_asm.obj `3953d00a…`, SHA-256 `281aa640…fc60f`.
