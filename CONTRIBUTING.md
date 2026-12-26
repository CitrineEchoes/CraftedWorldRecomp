# Contributing to CraftedWorldRecomp

Bug reports, testing on different hardware and code contributions are welcome.

## The one hard rule: no Nintendo files

Nothing owned by Nintendo may ever be committed or attached to an issue or pull request:

- no copies of the game in any form (game packages or extracted folders)
- no extracted game files (`extracted/`), no generated code (`generated/`), no game code library
  (`recomp_game.so`, `recomp_game.dll`), no fonts (`.bfttf` / Switch `.ttf`)
- no game assets of any kind: textures, models, music, text, level files - also not "just one file for testing"

`.githooks/pre-commit` refuses such files (`git config core.hooksPath .githooks`). Screenshots and short clips of the
game in bug reports are fine. Logs are fine too. Requests for game files are closed.

## Reporting bugs

Please include:

- what you did, what happened and what you expected, and where in the game (a screenshot or a short clip helps)
- the port's version, your OS, CPU, GPU and driver version
- the log: `CraftedWorldRecomp.log` in the install folder (it names a crash and the game's call chain)
- better than the log alone, a **report file** (Esc > **Game** > **Report a problem** > **Create a report**; after a crash, the
  next start offers it)
- for a graphics glitch, press **F9** where it happens: the frame's details go into the log
- a save from just before the problem helps a lot

## Code

- Match the style of the surrounding code; comments say why, not what.
- The game is the reference: a fix should make the port behave like the Switch, not hide a symptom. The debugging
  tools are environment variables (`RECOMP_*`), documented where they are read.
- Menu text: every new option needs a plain-English note in `runtime/ui/option_notes.h` (what it does, what is
  recommended), and its strings in `runtime/ui/lang/*.txt` (ten languages).
- The project's name, version and game are only in `project.mk`; what is this game's own goes in `runtime/hle/yoshi*.c` and
  `runtime/nvn/yoshi_*.c`.
- Building: [docs/linux.md](docs/linux.md), [docs/BUILD-windows.md](docs/BUILD-windows.md).
- Test a change in the game before sending it, and say in the pull request what you tested and on which hardware.

## Licence and credits

By sending a change you agree that it is published under this project's [LICENSE](LICENSE). If it uses code or a method from
another project, say so in the pull request: its licence must allow it, and it is credited in the README. Code written with
an AI tool is fine; say so, and test it as any other.

## How pull requests are handled

Every pull request is read line by line for anything harmful, then built and played before it is merged.
