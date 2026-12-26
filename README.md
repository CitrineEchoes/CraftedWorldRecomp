<p align="center"><img src="docs/icon/icon_512.png" width="160" alt="CraftedWorldRecomp's icon: a spotted egg in a dashed circle"></p>

# CraftedWorldRecomp

**CraftedWorldRecomp** is an unofficial native PC port of *Yoshi's Crafted World* (Nintendo Switch). It is made by
static recompilation and built on your PC from your own copy of the game. It is based on
[CaptainRecomp](https://github.com/CitrineEchoes/CaptainRecomp), the *Captain Toad: Treasure Tracker* port.

> [!IMPORTANT]
> **You must bring your own game.** This project contains **no game files, no game code and no assets**: only the
> installer and the source code. To play, you need **your own copy of Yoshi's Crafted World**, as a folder with its `exefs`
> and `romfs` folders inside. Instructions for getting game files are not provided.

> [!NOTE]
> **Version 0.8.0 is a first version for testing.** It is developed and tested on **Linux** (x86-64) with an NVIDIA graphics
> card. The **Windows** version is experimental: it hasn't been tested on a Windows PC yet. AMD and Intel cards have had
> little or no testing, and the macOS parts of the code haven't been tried with this game.

> [!NOTE]
> **Made with AI, tested by hand.** The code of this port was written by AI (Claude, through Claude Code), directed by the
> maintainer, who tests it by playing the game. The game hasn't been played from start to finish yet, so
> expect some bugs: reports are welcome.

## What it has

- The game at 60 FPS, with a choice of up to 240 FPS
- 16:9, 16:10, 21:9 and 32:9 screens, HDR, internal resolution, anti-aliasing, upscaling and sharpening options, and a wider camera
- The engine's own shadow, blur, bloom and vignette settings
- One to four players (the game itself has two; three and four are this port's addition, and less tested)
- Keyboard and mouse or a controller, with vibration (HD rumble on a DualSense, by cable or Bluetooth); the game shows the buttons of what you are playing with
- The shaders prepared before the first start
- Updates from inside the program: it looks for a new release at start (only GitHub is contacted, and it can be turned off) and
  installs it when you ask
- An installer and a settings menu in English, Spanish, French, German, Italian, Dutch, Portuguese (Brazil), Japanese,
  Korean and Chinese

Not in it: the eShop, amiibo and mods.

## What you need

- Linux (x86-64) with glibc 2.35 or newer: Ubuntu 22.04, Debian 12, Fedora 36, Arch... (or, experimental, 64-bit Windows)
- A 64-bit CPU (AVX2 recommended), a GPU with Vulkan 1.3 and an up-to-date driver
- 8 GB RAM (16 GB recommended)
- Your own copy of Yoshi's Crafted World, as a folder with `exefs` and `romfs`. No NSP / XCI files

## Settings

Open the menu with **F1** or **Esc**, or with a controller (Create + Options, View +
Menu or - and +, pressed together). L / R or Q / E change the category:

- **Display**: monitor, window mode, resolution, aspect ratio, frame rate, VSync, HDR
- **Graphics**: internal and dynamic resolution, anti-aliasing, upscaling, sharpening, textures, shadows and effects
- **Performance**: latency, shaders, the FPS counter and the performance overlay
- **Audio**
- **Controls** (every key and button) and **Layout** (what each does in the game)
- **Accessibility**: wide-screen camera and HUD, button prompts, vibration for each player, the left stick, the touch screen
- **Language**: the menu's and the game's
- **Game**: shaders, updates, reports and quitting the game

## Controls

| Switch | Keyboard and mouse | Controller |
|---|---|---|
| Right stick | Num 8 / 4 / 5 / 6 | right stick |
| Left stick | W A S D | left stick |
| A / B / X / Y | K / J / L / I | by position (east = A, south = B) |
| L / R, ZL / ZR | Q / E, 1 / 3 | shoulder buttons / triggers |
| + / - | Enter / Backspace | Start / Back |
| D-pad | arrow keys | d-pad |

Fullscreen: F11 or Alt+Enter. Everything can be rebound in the menu (Controls).

## Files

The install folder holds:

- your game data, the game code built from it
- `save/` (your saves), `cache/` (compiled shaders), `settings.ini`
- the log, `CraftedWorldRecomp.log`, and the last four starts' logs (`CraftedWorldRecomp.1.log` is the one before)
- `reports/`: the reports made for a problem

Never share the install folder: it holds Nintendo's game.

## Reporting a problem

In the game, press **Esc** > **Game** > **Report a problem** > **Create a report**. The menu shows where the file (a `.zip`)
was saved, and **Show the report file** opens its folder. Attach that file to the
bug report: it holds what's needed
(your system, processor, memory, graphics card and driver, your settings, the game's recent logs and the shader preparation's). Nothing is sent
by the game itself. If the game closed by itself, the next start offers the same file.

## Building from source

- Linux: [docs/linux.md](docs/linux.md). The program is built in a container (`tools/linux/appimage.sh`, then
  `tools/linux/dev_quick.sh` for quick runtime-only rebuilds); the game code generator runs from `tools/venv`.
- Windows (experimental): [docs/BUILD-windows.md](docs/BUILD-windows.md).

## How it works

- `tools/`: the recompiler (Python). `gen.py` lifts every function of the game's NSO modules to C (`lifter.py`).
- `runtime/`: the program. A module loader, a small Horizon kernel, IPC services, HLE of SDK functions, NVN on Vulkan
  with a Maxwell shader translator (`runtime/nvn`), the menu (Dear ImGui), the installer (`runtime/ui/setup.mm`), the
  game code build (`runtime/gamebuild.c`). What is this game's own is in `runtime/hle/yoshi*.c` and `runtime/nvn/yoshi_*.c`.
- `project.mk`: the project's name, identifiers and game, the only place with them. Everything else has generic names
  (`recomp_*`, `RECOMP_*`), so the code can start a port of another game.
- Debugging switches are environment variables (`RECOMP_*`), documented where they're read.

## Credits

This port is built on **[CaptainRecomp](https://github.com/CitrineEchoes/CaptainRecomp)** by CitrineEchoes and its
contributors, the *Captain Toad: Treasure Tracker* PC port (MIT license with an attribution condition: see
[LICENSE](LICENSE)): its runtime, renderer, menu, installer and tools. CaptainRecomp is itself built on **Super Odyssey PC
Recomp**, the *Super Mario Odyssey* PC port by Simon3Sarkis and its
contributors (MIT license), and on what that project credits:

- **Power Moon Recomp** by its contributors (MIT license).
- **[LAS Recomp](https://github.com/peiikai/LASRecomp)** by Peiikai and its contributors: the static recompiler,
  runtime and renderer, and the frame interpolation (MIT license).
- **[Odyssey Recomp](https://github.com/rwwo8/OdysseyRecomp)** by its contributors: the approach of compiling the drawn
  shaders before the first start (MIT license).
- **[PrimeRecomp](https://github.com/gminustwo/primerecomp)** by its contributors: the GPU ASTC texture decoder
  (`runtime/nvn/vulkan/astc_gpu.c`) and its GPU scratch memory (MIT license).
- **[Savage Wind Recomp](https://github.com/Revivedx/SavageWindRecomp)** by Revivedx and its contributors: how the motion
  sensor's orientation is handed to the game (MIT license).
- **[mkw-recomp](https://github.com/adriadam10/mkw-recomp)** by Adrià: the Switch 2 controller support over Bluetooth LE
  (`runtime/switch2*.c`, `switch2*.h`; MIT license). The Pro Controller 2's motion axes follow SDL's Switch 2 driver
  (zlib).
- **SuperTreasure** by BelmanteGu (MIT license): CaptainRecomp's frame rates above 60 were based on its method.
- **[RenHDrum](https://github.com/trzz1214/RenHDrum)** by Three-Dola: the HD rumble on a DualSense and the rumble on an Xbox controller (MIT or Apache 2.0).
- **[Kenney](https://www.kenney.nl)**: the button icons (Input Prompts, CC0).
- [Switchbrew](https://switchbrew.org) and [envytools](https://github.com/envytools/envytools): documentation of the
  Switch's system interfaces and the Maxwell GPU.
- An MIT-licensed open-source project's audio renderer and shader instruction decoders (`third_party/ryujinx/LICENSE.txt`).
- Libraries: [SDL 3](https://libsdl.org) (zlib), [Dear ImGui](https://github.com/ocornut/imgui) (MIT),
  [Vulkan Memory Allocator](https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator) (MIT),
  [shaderc](https://github.com/google/shaderc) (Apache 2.0), [SMAA](https://github.com/iryoku/smaa) (MIT),
  [AMD FSR 1](https://github.com/GPUOpen-Effects/FidelityFX-FSR) (MIT), the [Roboto](https://github.com/googlefonts/roboto)
  font (Apache 2.0), [FFmpeg](https://ffmpeg.org) (LGPL, linked dynamically).
- In the release, to build the game code on your PC: [Zig](https://ziglang.org) (MIT) with LLVM / Clang / LLD (Apache
  2.0 with LLVM exception) and MinGW-w64 headers; the generator runs on [Python](https://www.python.org) (PSF license)
  with [Capstone](https://www.capstone-engine.org) (BSD), [Unicorn](https://www.unicorn-engine.org) (GPL 2.0) and
  [LZ4](https://github.com/python-lz4/python-lz4) (BSD). The release carries every licence in `licenses/`.

## Legal

This is an unofficial fan project. It is not affiliated with, endorsed by or sponsored by Nintendo. *Yoshi's Crafted
World* and *Nintendo Switch* are trademarks of Nintendo. The icon is this
project's own drawing. No game files, game code, assets or fonts are included in this repository or its releases, and nothing built from your game files may be shared. You must provide your own legally
obtained copy of the game.

## License

The code of this repository is under the [MIT License](LICENSE) (it keeps the copyright notices of LAS Recomp, Power Moon
Recomp, Super Odyssey PC Recomp, Captain Toad PC Recomp, CaptainRecomp and SuperTreasure). What this project adds for Yoshi's Crafted World is plain MIT. The part that comes from CaptainRecomp also carries an
**attribution condition**: whoever uses, adapts or ports any of it - by hand or with an AI tool - must credit CaptainRecomp
with a link to its repository in their README and in their credits or release notes (details in [LICENSE](LICENSE)).
Third-party components keep their own licenses (above, and in `third_party/`).
The license covers this project's code only: it grants nothing for Nintendo's game.
