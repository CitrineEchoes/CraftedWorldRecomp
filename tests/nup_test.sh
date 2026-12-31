#!/bin/bash
# nup_test.sh <nup_test program> <a checkout of github.com/a55uka/nup> <folder>: made-up game files packed by the format's own
# tool, read back (tests/nup_test.c), all in a new folder made in that one. PYTHON: one with zstandard, which the tool needs.
set -euo pipefail
T=$(realpath "$1") N=$(realpath "$2") PY=${PYTHON:-python3}
mkdir -p "$3"
D=$(mktemp -d -p "$(realpath "$3")" run-XXXX)
cd "$D"
mkdir -p dump/base/exefs dump/base/romfs/PJ033/Content/Paks/sub dump/base/romfs/empty dump/updates/65536/exefs dump/updates/65536/romfs
cd dump
"$PY" - <<'P'
import random
r = random.Random(1)
w = lambda p, d: open(p, 'wb').write(d)
w('base/exefs/main', b'NSO0' + r.randbytes(300000)); w('base/exefs/sdk', b's' * 3000000); w('base/exefs/rtld', b'r'); w('base/exefs/main.npdm', b'META' + bytes(0x300))
w('base/romfs/PJ033/Content/Paks/a.pak', r.randbytes(5 << 20)); w('base/romfs/PJ033/Content/Paks/b.pak', bytes(9 << 20) + b'end')
w('base/romfs/PJ033/Content/Paks/sub/c', b''); w('base/romfs/z.txt', b'z'); w('base/romfs/PJ033/Content/Paks/d.pak', r.randbytes(1048576))
w('updates/65536/exefs/main', b'NSO0' + bytes(5000)); w('updates/65536/romfs/z.txt', b'z')
P
cd ..
PYTHONPATH="$N/tools/nup" "$PY" -m nup.cli pack dump game.nup -q --title-id 0100000000000001
"$T" game.nup dump/base
