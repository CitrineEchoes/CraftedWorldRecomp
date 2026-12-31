<h1 align="center">CraftedWorldRecomp</h1>

<p align="center"><img src="docs/icon/icon_512.png" width="180" alt="CraftedWorldRecomp"></p>

<p align="center">
  <b>English</b> · <a href="README_ES.md">Español</a>
</p>

<p align="center">
  <img alt="Version" src="https://img.shields.io/badge/Version-0.2.0-F5B81C?style=flat-square">
  <img alt="Game" src="https://img.shields.io/badge/Game-1.0.0-6CA82B?style=flat-square">
  <img alt="Linux" src="https://img.shields.io/badge/Linux-x86--64-1F6FEB?style=flat-square&logo=linux&logoColor=white">
  <img alt="Windows" src="https://img.shields.io/badge/Windows-x86--64-1F6FEB?style=flat-square">
  <img alt="Vulkan" src="https://img.shields.io/badge/Vulkan-1.3-AC162C?style=flat-square&logo=vulkan&logoColor=white">
  <a href="LICENSE"><img alt="License" src="https://img.shields.io/badge/License-MIT-3DA639?style=flat-square"></a>
</p>

<p align="center">
  <a href="https://recomplauncher.com"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>
</p>

> **Bring your own game.** You need your own copy of *Yoshi's Crafted World* for Nintendo Switch, **version 1.0.0**, as a `.nup`
> file or as a folder with its `exefs` and `romfs` folders inside (no NSP or XCI files). Version 1.0.1 doesn't work.
> This repository ships **no game files, no game code and no game assets**, and does not help you obtain them. Everything that
> comes from the game is made on your PC, from your own copy.
> If you use this repository as a reference, or take inspiration from how I implemented a
feature for your own (even if you rewrite the code from scratch or with AI), a mention or a link in your credits would be greatly
appreciated. It helps a lot to make visible the time and testing behind it.

## What is this?

The Nintendo Switch game *Yoshi's Crafted World*, statically recompiled into a native PC program. It is **not** an emulator:
the game's ARM64 code is translated to C ahead of time, compiled for your PC, and linked to a runtime with a Vulkan renderer,
PC controls, an installer and a settings menu.

Version 0.2.0 is an early one, for testing. The game is playable, but it hasn't been played from start to finish yet, so expect
some bugs and keep a copy of your `save/` folder.

## What it adds

- **Frame rate:** 60, 120, 144 or 240 FPS, with the game always at its own speed.
- **Screen shapes:** 16:9, 16:10, 21:9 and 32:9, with a wider camera if you want it, and the counters at the edges or centred.
- **Picture:** internal and dynamic resolution, SMAA, AMD FSR 1 upscaling, sharpening, sharper textures, anisotropic filtering
  up to 16x, and the game's own shadows, background blur, motion blur, bloom and vignette to change or turn off.
- **Accessibility:** the bars of the cutscenes can be taken away, and the disguised red coins shown red from the start, and the hidden winged clouds shown too.
- **Mods and translations:** put each one in its own folder inside `mods/`, as made for the console (with its `romfs`), or a
  `.pak` file on its own. **Esc** > **Game** > **Mods** turns them on and off; your game's files aren't changed.
- **One to four players:** the game has two; three and four are this port's addition.
- **Keyboard and mouse, or controllers:** every button can be changed, and the game shows the buttons of what you are playing with.
- **Vibration for each player,** with HD rumble on a DualSense by cable or Bluetooth.
- **Shaders prepared before you play,** so the game doesn't stutter while it makes them.
- **Installer, settings menu and updates** inside the program, in ten languages besides English.

| ![The installer](docs/images/installer.png) | ![Installing](docs/images/installing.png) |
| :---: | :---: |
| Choose your game's folder | The game is built on your PC, once |
| ![The Graphics page](docs/images/graphics.png) | ![The Controls page](docs/images/controls.png) |
| Graphics settings | Every button can be changed |

## Get playing

### What you need

- Linux (x86-64) with glibc 2.35 or newer: Ubuntu 22.04, Debian 12, Fedora 36, Arch...
- Or Windows 11 (x86-64); with AMD cards it is experimental
- A graphics card with Vulkan 1.3 and an up-to-date driver
- A 64-bit processor (AVX2 recommended), with 4 cores or more recommended
- 8 GB of RAM with a dedicated graphics card (16 GB recommended). **With integrated graphics, 16 GB:** on Windows with 8 GB, the
  graphics can't use enough memory and the game closes at the start (the installer warns you, and lets you go on)
- About 12 GB of free space
- Your own copy of the game, version 1.0.0, as a `.nup` file or a folder with `exefs` and `romfs`

### Supported game version

| Game version | Build ID of `exefs/main` | Works |
| --- | --- | --- |
| 1.0.0 | `7253A3BBE715D092` | Yes |
| 1.0.1 (update of April 2019) | `44AE9FD12897C702` | No |

**The installer checks it** as soon as you choose it, before copying anything: it looks for `exefs` and `romfs`, reads the
build ID in `exefs/main` and makes sure `sdk` is there. With version 1.0.1 it tells you so and doesn't go on; with any other game,
neither. It doesn't compare every file, so a damaged `romfs` isn't noticed at this point.

### Quick start (Linux)

1. Download the AppImage from [Releases](https://github.com/CitrineEchoes/CraftedWorldRecomp/releases) and put it in a folder of its
   own.
2. Make it executable and open it:
   ```sh
   chmod +x CraftedWorldRecomp-*-linux-x86_64.AppImage
   ./CraftedWorldRecomp-*-linux-x86_64.AppImage
   ```
3. Choose your game's folder, or drop it on the window.
4. Press **Install**. It copies the game's data, builds its code and prepares the shaders. It takes several minutes, once;
   on an old processor with 2 cores it can take hours.
5. Press **Play**. From then on, opening the AppImage starts the game.

More about Steam, updates and problems at start: [docs/linux.md](docs/linux.md).

### Controls

| In the game | Keyboard | Switch buttons |
| --- | --- | --- |
| Move | W A S D | Left stick |
| Jump, hold to flutter | K | A |
| Gobble | J | B |
| Toss an egg | L, E or 3 | X, R or ZR |
| Crouch | Q or 1 | L or ZL |
| Ground pound | S + K in the air | Left stick down + A in the air |
| Pause | Enter | + |

This is the game's Type A. On other controllers the buttons go by position. **Esc** or **F1** opens the settings menu; with a
controller, press its two centre buttons together. **F11** changes between window and full screen.

## Tested on

| System | Graphics card | State |
| --- | --- | --- |
| Linux | NVIDIA GeForce RTX 5060 Laptop | Developed and played here |
| Linux | Intel, integrated | Short tests only |
| Linux (Bazzite) | AMD Radeon, Lenovo Legion Go 2 | Installed and played for a while, at 60 FPS |
| Windows 11 | NVIDIA GeForce RTX 5060 Laptop | Played at 60 FPS |
| Windows 11 | Intel, integrated | Works; short tests only, under 60 FPS at a high resolution |
| Windows | AMD | **Experimental:** since 0.1.2 there is a fix for huge polygons and low FPS, not yet tried on a real card |

## What to expect

- Only [version 1.0.0 of the game](#supported-game-version) works.
- Three and four players have been tested mostly with simulated controllers, and few levels to their end.
- HD rumble has only been tested with simulated controllers. With several DualSenses by cable, only the first has it.
- The eShop, amiibo and HDR are not supported.
- Mods that change the game's code (`exefs`) can't work: the code is recompiled. Mods made for version 1.0.1 may not work either.
- If the game closes by itself, it shows what happened and where the report is. To make one yourself: **Esc** > **Game** >
  **Report a problem**. Attach that file to your [issue](https://github.com/CitrineEchoes/CraftedWorldRecomp/issues); nothing is
  sent by itself.
- **Never** share your install folder or attach game files: they are Nintendo's.

## Under the hood

```text
Your own copy (exefs + romfs)
        │
        ▼
  Installer: checks the game's version and copies its data
        │
        ▼
  tools/gen.py: ARM64 code to C (only on your PC, never in this repository)
        │
        ▼
  Compiled for your PC
        + runtime/ (Switch system services, Vulkan renderer, sound, controls, menu)
        │
        ▼
  The game, running natively
```

- [Linux](docs/linux.md): installing, updating, Steam and building from source
- [Windows](docs/BUILD-windows.md): building
- [Crash reports](docs/CRASH-REPORTS.md): what they hold and how they are made
- [Release notes](docs/release-notes/0.2.0.md)

The project's name and game are set in one place, `project.mk`; what is only this game's is in `runtime/hle/yoshi*.c` and
`runtime/nvn/yoshi_*.c`.

## Credits and licence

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
  [libdeflate](https://github.com/ebiggers/libdeflate) (MIT),
  [AMD FSR 1](https://github.com/GPUOpen-Effects/FidelityFX-FSR) (MIT), the [Roboto](https://github.com/googlefonts/roboto)
  font (Apache 2.0), [FFmpeg](https://ffmpeg.org) (LGPL, linked dynamically).
- In the release, to build the game code on your PC: [Zig](https://ziglang.org) (MIT) with LLVM / Clang / LLD (Apache
  2.0 with LLVM exception) and MinGW-w64 headers; the generator runs on [Python](https://www.python.org) (PSF license)
  with [Capstone](https://www.capstone-engine.org) (BSD), [Unicorn](https://www.unicorn-engine.org) (GPL 2.0) and
  [LZ4](https://github.com/python-lz4/python-lz4) (BSD). The release carries every licence in `licenses/`.

The code of this repository is under the [MIT License](LICENSE), which keeps the copyright notices of the projects it comes from.
The part that comes from CaptainRecomp also has an **attribution condition**: whoever uses, adapts or ports any of it, by hand or
with an AI tool, must credit CaptainRecomp with a link to its repository in their README and in their credits or release notes
(details in [LICENSE](LICENSE)). Third-party components keep their own licences.

*Yoshi's Crafted World* and *Nintendo Switch* are trademarks of Nintendo. This is an unofficial, non-commercial fan project, not
affiliated with or endorsed by Nintendo. The licence covers this project's code only. The icon is this project's own drawing.

## Credits and inspiration

I'm glad if this project helps you! If you use this repository as a reference, or take inspiration from how I implemented a
feature for your own (even if you rewrite the code from scratch or with AI), a mention or a link in your credits would be greatly
appreciated. It helps a lot to make visible the time and testing behind it.

## Donations

Thank you for wanting to support it! This project is made purely for fun and I don't accept donations. If you want to give something
back, the best you can do is star the repository, report bugs, share it, or give credit if it helped you as a reference.

## Contributing

Bug reports, fixes and notes about how it runs on your PC are welcome: start with [CONTRIBUTING](CONTRIBUTING.md).

## Use of AI

The code of this port and this documentation were written with AI (Claude, through Claude Code). The maintainer directs the project,
decides what it has and how it looks, and tests it by playing. The projects it is built on are the work of their authors: see
[Credits and licence](#credits-and-licence).
