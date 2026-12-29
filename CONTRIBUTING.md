# Contributing

- **Nothing from the game goes into the repository:** no exe, DLL, shader, asset, save, capture, decompiled or generated code. `.gitignore`
  stops the usual kinds of files; the rest is up to you. This holds for issues and pull requests too.
- **Do not copy** code of the game, of its decompilation or of middleware with a closed licence. Describe what it does and write your own.
- **Addresses belong to one build of the exe.** Name the version, and put facts that the port uses in `recomp/overrides/<SHA-256>.toml`.
- A line of a log that says something is missing or wrong starts with `[RED] `.
- Leave unsaid what you did not check, or say that you did not.

## Tests

Run those of the area that you change, and name in the pull request what the run lists as left out:

```bash
python3 tests/run.py lifter     # recomp/
python3 tests/run.py runtime    # runtime/, host/w3win; builds and starts the whole game, which takes the screen
python3 tests/run.py memory     # memory order and atomics
python3 tests/run.py com        # host/w3dx, recomp/com.py; takes the screen
```

They need `uv`, Homebrew's `llvm`, `lld` and `mingw-w64`, Rosetta, the exe in `~/w3-work/bin/w3-pc-5.02/bin/x64_dx12`, the whole
game in `~/w3-work/game/w3-pc-5.02` and Mullion in `~/w3-work/mullion-next`. A test that lacks something says so and counts as failed.
`eh` needs `eh.exe`, which only MSVC on Windows can build ([tests/fixtures/eh](tests/fixtures/eh)).

For a change of speed, measure before and after on the same place of the game, and give both numbers.
