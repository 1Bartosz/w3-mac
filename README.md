<div align="center">

<img src="docs/images/icon.png" width="128" alt="A sword that points down into a tray">

# The Witcher 3, native on Apple silicon

**An unofficial port: the Windows game, translated ahead of time to arm64 and Metal.**<br>
No Wine. No Rosetta. No emulator. Just your own copy of the game and a few minutes of building.

![Apple silicon](https://img.shields.io/badge/Apple_silicon-arm64-257de0)
![macOS 26.4 or newer](https://img.shields.io/badge/macOS-26.4+-257de0)
![Game version 5.02 from GOG](https://img.shields.io/badge/game-5.02_GOG-6a4ce2)
![MIT licence](https://img.shields.io/badge/licence-MIT-008a17)

**[Install](#install-it)** · **[Performance](#how-fast-it-is)** · **[What works](#what-works)** · **[Build it yourself](#build-it-yourself)** · **[How it works](docs/how-it-works.md)**

</div>

> [!IMPORTANT]
> **You need your own copy of the game.** Nothing from the game is in this repository: no code, no data, no shaders.
> The tools make everything from the files that you own. An unofficial project, not connected with, or endorsed by, CD PROJEKT RED.

## Why try it

- ⚡ **Faster than CrossOver** on the same Mac and settings: by 17 to 33% on our three test routes.
- 🖥️ **MetalFX built in**: upscaling, and on macOS 27 also Frame Generation, both in the game's own menu.
- 🎯 **"Smooth" mode** changes the resolution as you play, to keep an even pace: **60 FPS** with a lighter picture (50 on a 100 Hz monitor),
  or **40 FPS** with that of the preset you chose, High for example (33 on a 100 Hz monitor).
- 📊 **FPS HUD** with real and generated frames, the load of the CPU and the GPU, memory and temperature.
- 🎮 **A real Mac application**: full screen, controllers, and Command as a second Alt for the quick dodge.
- 📦 **A simple installer** that takes the files as you downloaded them from GOG. No Xcode, no Homebrew, no Terminal.

## How fast it is

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/images/fps-dark.svg">
  <img src="docs/images/fps-light.svg" width="760" alt="Average FPS, this port against CrossOver 26.3: village 46.9 against 40.0, Novigrad 53.7 against 42.8, Toussaint 41.9 against 31.8">
</picture>

<details>
<summary><b>All the numbers, and how they were measured</b></summary>

<br>

| Route | Upscaling "Auto": port / CrossOver | No upscaling: port / CrossOver |
|---|---|---|
| Village (Yantra) | **46.9** / 40.0 | **30.9** / 25.5 |
| Novigrad | **53.7** / 42.8 | **33.3** / 26.2 |
| Toussaint | **41.9** / 31.8 | **28.8** / 21.6 |

- Average FPS on fixed routes of 49 s, on foot and on horseback, with the same version of the game in CrossOver 26.3 with
  D3DMetal 3.0. MacBook Pro M5, 1920×1080, preset High, no ray tracing, no HairWorks, no frame generation, the same settings file.
- With "Auto" the port upscales with MetalFX and CrossOver with the game's FSR; the quality of the two was not compared.
- For Novigrad the numbers are of passes that ended in like places: people in the streets change the route.
- The port had no frame longer than 100 ms, CrossOver one. The first start is slower, as Metal compiles the shaders then.

</details>

> [!TIP]
> For the smoothest picture turn on both **"Smooth: 60 FPS"** and **"MetalFX Frame Generation"**. On a 100 Hz monitor the game then makes
> about 50 frames a second of its own and shows 100. Without "Smooth" the added frames may not fit, and the port pauses
> them while they would cost more than they give.

## Install it

**You need** a Mac with Apple silicon, macOS 26.4 or newer, and the game from GOG in **exactly version 5.02**. The building needs
4 GB of free space, and the unpacked game 65 to 100 GB.

1. **Download** the game's offline installer from GOG: `setup_….exe` with all its `.bin` files.
2. **Get** the port's installer from [Releases](../../releases) and open it. Apple has not checked it, so macOS refuses at first:
   System Settings → Privacy & Security → Open Anyway.
3. **Choose** the folder with the downloaded files, or an installed game copied from Windows.
4. **Wait** for it to build, 3 to 4 minutes on an M5 besides the unpacking, and play.

[installer/README.md](installer/README.md) has every step, and what to do when something goes wrong.

## What works

| | With version 5.02 |
|---|---|
| ✅ | Menu, loading and saving |
| ✅ | Fighting |
| ✅ | Riding and running, on three maps |
| ✅ | Keyboard, mouse and controllers |
| ✅ | MetalFX upscaling; Frame Generation on macOS 27 |
| ❓ | Not tried: a playthrough from start to end, vibrations of a controller |
| ❌ | Ray tracing and HairWorks; the menu does not offer them |
| ❌ | Online services: no GOG Galaxy, no telemetry |
| ❌ | Steam, other versions of the game, and mods that change the exe or load DLLs |

### Have another Mac? You can help

All of this was tried on **one Mac**: an M5 with macOS 27.3. The code has no instruction that an M1 lacks, but whether the game
runs on an M1 to M4, nobody knows yet. **[Tell us how it went on yours](../../issues/new/choose)**, also when it simply works.

## Build it yourself

[docs/building.md](docs/building.md) has every step. Once Mullion is built, it comes down to:

```bash
uv run recomp/generate.py "$GAME/bin/x64_dx12/witcher3.exe" --survey survey --name w3-pc-5.02 \
  --module "$GAME/bin/x64_dx12/PhysX3Common_x64.dll=w3-physx-5.02" --mullion ~/w3-work/mullion-next
```

> [!WARNING]
> What comes out holds code made from the game. **Keep it to yourself: do not publish or share it.**

<details>
<summary><b>Which files of the game fit</b></summary>

<br>

All addresses belong to one build, so the files are checked by SHA-256:

| File in `bin/x64_dx12` | SHA-256 |
|---|---|
| `witcher3.exe` | `6d0d60127b4fdd9b06d7f4027350bcb2386c1d4b3369424bb41b5510ed5fa534` |
| `PhysX3Common_x64.dll` | `89b0067b6e85fcf02c89cdeeb3de21a5fcbb8598e38e5b7e2655f316a6074091` |

To unpack the files from GOG without the installer: `python3 installer/unpack.py <setup.exe> <folder>`.

</details>

## Under the hood

```mermaid
flowchart LR
  exe["witcher3.exe<br>x86-64"] --> rec["recompiler"] --> c["C code"] --> arm["native arm64"]
  arm --> win["w3win<br>the part of Windows<br>that the game uses"] --> mac["macOS"]
  arm --> dx["w3dx + Mullion<br>Direct3D 12"] --> metal["Metal"]
```

About 168 000 functions of the game become C and then native code, before the game ever starts. Exceptions, threads and the memory
order of x86 stay as the game expects them. [How it works](docs/how-it-works.md) tells the whole story.

<details>
<summary><b>What is where in this repository</b></summary>

<br>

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

</details>

Want to change something? [CONTRIBUTING.md](CONTRIBUTING.md) says what a change needs.

## Licence

[MIT](LICENSE) for what is in this repository. Mullion is a separate library under LGPL 2.1 or later; the rest that an
installer packs is listed in [installer/NOTICES.md](installer/NOTICES.md).

The Witcher is a trademark of CD PROJEKT S.A. The licence gives no right to the game, its code or its assets.
Most of this code was written with Claude, an AI model by Anthropic.
