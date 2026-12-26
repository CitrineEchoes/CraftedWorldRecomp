#!/bin/bash
# RenHDrum (github.com/trzz1214/RenHDrum, MIT OR Apache-2.0): the Switch's HD rumble on a DualSense's voice-coil
# actuators (runtime/hle/renhdrum.c loads it at run time; without it the vibration is SDL's two motors, as before).
# The author's release binaries at a pinned version, checked against their sha256 (the release's SHA256SUMS), into
# build/renhdrum/: librenhdrum.so (Linux; the release calls it librenhdrum-linux-x64.so) and renhdrum.dll (Windows). The header and the licences are in
# third_party/renhdrum/. tools/linux/dev_quick.sh and package.sh copy the library next to the program.
set -euo pipefail
cd "$(dirname "$0")/.."
. tools/fetch.sh
O=build/renhdrum
mkdir -p "$O"
R=https://github.com/trzz1214/RenHDrum/releases/download/v0.8.1
fetch_file "$R/librenhdrum-linux-x64.so" "$O/librenhdrum.so" 3c3e5432388762dd56e06a2a5d50fb19b374b201008c6c345d2e18f2a464be39
fetch_file "$R/renhdrum.dll" "$O/renhdrum.dll" 269831dd5933475269638d65bce6dae48fdc38bc37a04d6e877ca209f5d5a11c
fetch_file "$R/renhdrum.h" "$O/renhdrum.h" c6de85c62e871b37f2fa6138b3d0f7ed49da653c4fe3d7da1129c7acacc2feee
cmp -s "$O/renhdrum.h" third_party/renhdrum/renhdrum.h || { echo "fetch_renhdrum: the release's header differs from third_party/renhdrum/renhdrum.h"; exit 1; }
echo "RenHDrum v0.8.1 in $O"
