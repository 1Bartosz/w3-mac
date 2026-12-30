# The Witcher 3 on Apple silicon: a static recompilation

An unofficial port of the Windows version of The Witcher 3 Remastered to Macs with Apple silicon. The x86-64 code of the
game is translated ahead of time to C and compiled to native arm64; Direct3D 12 becomes Metal. There is no Wine, no
Rosetta and no emulator at run time.

> **You need your own copy of the game.** Nothing from the game is in this repository: no code, no data, no shaders.
> The tools make everything from the files that you own. Not connected with, or endorsed by, CD PROJEKT RED.

**State:** the game runs. With version 5.02 the menu, loading a save and riding and running on three maps were tried; fighting,
saving and controllers only with 5.01, the target before it. All of that on one Mac (M5, macOS 27.3), so take it as a research
project and not as a finished product.

## How fast it is

Average FPS on fixed routes of 49 s, on foot and on horseback, against the same version of the game in CrossOver 26.3
with D3DMetal 3.0. MacBook Pro M5, 1920×1080, preset High, no ray tracing, no HairWorks, no frame generation, the same settings file.

| Route | Upscaling "Auto": port / CrossOver | No upscaling: port / CrossOver |
|---|---|---|
| Village (Yantra) | **46.9** / 40.0 | **30.9** / 25.5 |
| Novigrad | **53.7** / 42.8 | **33.3** / 26.2 |
| Toussaint | **41.9** / 31.8 | **28.8** / 21.6 |

- With "Auto" the port upscales with MetalFX and CrossOver with the game's FSR; the quality of the two was not compared.
- For Novigrad the numbers are of passes that ended in like places: people in the streets change the route.
- The port had no frame longer than 100 ms, CrossOver one. The first start is slower, as Metal compiles the shaders then.

A setting "Smooth" in the game's own menu does less work per frame, and changes the resolution to keep an even pace: 60 FPS, or 50 on a 100 Hz monitor. "MetalFX Frame Generation", a setting of its own, adds frames in between.
Turn on both: on a 100 Hz monitor the game then makes about 50 frames of its own and 100 are shown.
Without "Smooth" the added frames may not fit, and the port pauses them while they would cost more than they give.

"FPS HUD" in the display menu shows the frames a second, how many of them were generated, the load of the CPU and the GPU, memory and
the temperature of the chip. Command is a second Alt, the key of the quick dodge; so Cmd-Q does not end the game.

## What you need

- a Mac with Apple silicon. The code asks for macOS 15 and has no instruction that an M1 lacks, but only an M5 with macOS 27.3 was tried
- the game from GOG in **exactly version 5.02**. Its files are checked by SHA-256, as all addresses belong to one build:

| File in `bin/x64_dx12` | SHA-256 |
|---|---|
| `witcher3.exe` | `6d0d60127b4fdd9b06d7f4027350bcb2386c1d4b3369424bb41b5510ed5fa534` |
| `PhysX3Common_x64.dll` | `89b0067b6e85fcf02c89cdeeb3de21a5fcbb8598e38e5b7e2655f316a6074091` |

The offline installer that GOG gives to download is enough: `setup_….exe` with its `.bin` files. The installer below unpacks it;
without the installer, `python3 installer/unpack.py <setup.exe> <folder>` does. A folder copied from Windows works too.

## Installing

The installer in [Releases](../../releases) builds the application on your Mac from your own copy of the game, without Xcode or
Homebrew. It takes the files as downloaded from GOG or an installed game. The building takes 3 to 4 minutes on an M5 and
needs 4 GB of free space, besides 65 to 100 GB for the unpacked game. [installer/README.md](installer/README.md) has the steps.

It was tried only on the Mac that it was made on, cut off from every developer tool and with an empty home folder.
**If you have another Mac or an older macOS, please [say how it went](../../issues/new/choose)**, also when it works.

## Building

In short, once Mullion is built ([docs/building.md](docs/building.md) has every step):

```bash
uv run recomp/generate.py "$GAME/bin/x64_dx12/witcher3.exe" --survey survey --name w3-pc-5.02 \
  --module "$GAME/bin/x64_dx12/PhysX3Common_x64.dll=w3-physx-5.02" --mullion ~/w3-work/mullion-next
```

What comes out holds code made from the game. **Keep it to yourself: do not publish or share it.**

## What does not work

- No ray tracing and no HairWorks; the menu does not offer them.
- No online services: no GOG Galaxy, no telemetry.
- Only version 5.02 from GOG. Mods that change the exe or load DLLs cannot work.
- The list of graphics pipelines prepared at the start still comes from 5.01 and fits a part of 5.02 (96 of 337), so new
  places can stutter once.
- Not tried: other Macs, macOS older than 27.3, vibrations of a real controller, a playthrough from start to end.

## What is where

| Folder | What is in it |
|---|---|
| `recomp/` | the recompiler: x86-64 to C; `overrides/` has facts about one exe that the tools cannot find |
| `runtime/` | `w3rt`: loads the image, threads, exceptions, indirect calls, x86 memory order |
| `host/w3win/` | the part of Windows that the game uses, on macOS |
| `host/w3dx/` | graphics made for this game, on top of [our version of Mullion](https://github.com/1Bartosz/mullion/tree/w3-native-next) (D3D12 to Metal) |
| `survey/` | addresses of functions and jump tables of the exe and the DLL: numbers, no code |
| `installer/` | an application that builds the port on a Mac without Xcode or Homebrew |
| `tools/` | analysis of the exe, the application, the installer |
| `tests/`, `gfx/` | tests; tools for shaders |

[docs/how-it-works.md](docs/how-it-works.md) tells how the parts fit together, [CONTRIBUTING.md](CONTRIBUTING.md) what a change needs.

## Licence

[MIT](LICENSE) for what is in this repository. Mullion is a separate library under LGPL 2.1 or later. The rest that an
installer packs is listed in [installer/NOTICES.md](installer/NOTICES.md).

The Witcher is a trademark of CD PROJEKT S.A. The licence gives no right to the game, its code or its assets.

Most of this code was written with Claude, an AI model by Anthropic.
