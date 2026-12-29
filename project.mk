# Which game this is: the only place with the project's own names. To start another project from this code, change these
# values (and the icon: docs/icon, runtime/ui/prompts/app_icon.png); everything else is called recomp_* / RECOMP_*.
# One "NAME = value" a line, no quotes: read by the Makefile (which makes build/inc/project.h from it, for the C code) and
# by the packaging scripts (tools/project.sh).

# The project's name (window title, menu, messages, release files) and the program's and the settings program's file names
APP_NAME = CraftedWorldRecomp
APP_EXE = CraftedWorldRecomp
APP_CONFIG = CraftedWorldConfiguration
APP_CONFIG_NAME = CraftedWorldRecomp Configuration
# Folders and identifiers: ~/.local/share/<id>, ~/.config/<id>, ~/.cache/<id>; io.github.<id> on macOS
APP_ID = craftedworldrecomp
APP_VERSION = 0.1.2

# The game: its name and its program id (in its exefs/main.npdm)
APP_GAME = Yoshi's Crafted World
APP_PROGRAM_ID = 0x01006000040C2000
# A folder that tells its RomFS (from the RomFS's root): how the installer knows the player's copy
APP_ROMFS_DIR = PJ033/Content/Paks
# Its add-on content's name, and a file that tells its folder; empty: none, the installer doesn't ask for one
APP_DLC =
APP_DLC_FILE =

# The GitHub repository ("owner/name") whose releases the updater looks at; empty: no update checks, no network request
APP_UPDATE_REPO = CitrineEchoes/CraftedWorldRecomp
# The Discord application (its id; its "logo" picture is shown); empty: no Discord
APP_DISCORD_ID =
