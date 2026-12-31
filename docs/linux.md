# CraftedWorldRecomp on Linux

The Linux version is an AppImage: one file that runs on desktop distributions with glibc 2.35 or newer (Ubuntu 22.04,
Debian 12, Fedora 36, Arch, ...).

You need a graphics card with a Vulkan 1.3 driver (Mesa RADV / ANV / NVK, or NVIDIA's), a 64-bit x86 CPU (AVX2
recommended; older ones work, slower), 8 GB of RAM, about 12 GB of free space to install, and the extracted **`exefs`**
and **`romfs`** folders (or a `.nup` file) of your own copy of Yoshi's Crafted World, version 1.0.0.

So far it has been tested on an NVIDIA card only.

## Installing

Put the AppImage in a folder of its own, where you can write: by default the game is installed next to it.

    chmod +x CraftedWorldRecomp-0.2.0-linux-x86_64.AppImage
    ./CraftedWorldRecomp-0.2.0-linux-x86_64.AppImage

The installer asks for your game (its folder or a `.nup` file) and shows what it will install and where. Then
it copies the game data, builds the game code for your PC and prepares the shaders. It does this once and takes several
minutes.

From then on, opening the AppImage starts the game. After a driver update, or when the game meets shaders it hasn't
prepared, a page can show for a moment while they are.

If the AppImage won't start with a FUSE error, install your distribution's `fuse3` package, or run it with
`APPIMAGE_EXTRACT_AND_RUN=1`.

## Updating

The game looks for a new release each time it starts and shows a note when there is one. **Esc > Game > Download and
install** puts it in the AppImage's place, and **Restart now** starts it. It uses the system's `curl` and contacts only GitHub;
**Check at start** turns the look at start off.

By hand: download the new AppImage and put it in the same folder, in the old one's place. Either way your game data, saves and
settings stay. If the new version needs it, the game code is built again (a few minutes, once).

## Adding it to Steam

In Steam: **Games > Add a Non-Steam Game to My Library > Browse**, and choose the AppImage.

The game's logic runs at 60 steps a second, so don't limit the frame rate below 60: a 30 or 40 FPS limit slows the game
itself down. For more than 60 FPS, use the menu's **Display > Frame rate**.

## Where things are

In the AppImage's own folder, or in the one you chose in the installer:

- `extracted/`: your game data and the game code built from it (`recomp_game.so`)
- `save/`: your saves
- `cache/`: compiled shaders, in portable mode (Esc > Game > Portable mode, or in the installer; `portable.txt` turns it on). Without
  it they are in `~/.cache/craftedworldrecomp`, in a folder with the number kept in `cache-id.txt`
- `settings.ini`: your settings
- `reports/`: the reports made for a problem (Esc > Game > Report a problem, or after a crash)
- `CraftedWorldRecomp.log`: the log of this start; `CraftedWorldRecomp.1.log` to `.4.log`: the four before
- `cache/prepare.log`, `cache/prepare-pipelines.log`: the last shader preparation's logs (`.1.log` to `.3.log`: the
  ones before)

The folder can be renamed or moved, with the AppImage in it or beside it. If the game isn't found after that, choose its folder in the
installer: it is used as it is. `data-folder.txt`, next to the AppImage, holds the folder you chose. If the AppImage's folder can't be written to,
`~/.local/share/craftedworldrecomp` (or `$XDG_DATA_HOME/craftedworldrecomp`) is used.

`RECOMP_DATA_ROOT=<folder>` uses another folder for one start.

To uninstall, delete those files and the AppImage (keep `save/` if you want your saves).

## Reporting a problem

In the game: **Esc** > **Game** > **Report a problem** > **Create a report**, then attach that file to a
bug report and say what happened
and where. The report is a `.zip`: it has your distribution, kernel, processor, memory, graphics card, driver, Vulkan layers and how
the game was started, your settings, this start's log, the ones before it and the shader preparation's. If the game
closed by itself (out of memory, for example), the next start makes the report from that session's log and offers it.
Never attach game files: nothing from `extracted/` or `dlc/`.

## Building it

With podman installed, from the repository's folder:

    tools/linux/appimage.sh x86_64    # the AppImage, in build/dist/ (or: make appimage)
    tools/linux/dev_quick.sh          # after that, only the program again, in build/linux/x86_64/AppDir

Where SELinux keeps the container from reading a checkout in your home folder (Fedora), put
`PODMAN_RUN_OPTS="--security-opt label=disable"` before the command.

It is built in Ubuntu 22.04 containers, so it runs on that and newer distributions. No game files are needed or included.
