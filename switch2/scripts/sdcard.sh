#!/bin/bash
# Host step (Git Bash or Linux): lay out the Switch 2 SD card folder switch/infamous2-port/ under <dir> (the card's
# root while it sits in the PC's reader, or any folder you copy to the card yourself). The US PSN copy (NPUA80638)
# in the layout the PC port's setup uses for it: the game as the disc, Sony's 01.03 update on dev_hdd0.
#   ../Infamous2Recomp.nro, ../Infamous2Recomp-quiet.nro   the program, in switch/ itself (work/out-switch2; the
#                                                     -fg NROs too when frame generation was linked)
#   EBOOT.elf                                         the decrypted 01.03 EBOOT (eboot/EBOOT_upd104.elf)
#   env.txt                                           settings (switch/env.txt.example + switch2/env-switch2.txt; kept if there)
#   logs/                                             live logs, read over FTP while the game runs
#   game/disc/PS3_GAME                                the game folder (NPUA80638: PARAM.SFO, USRDIR, ...; ~15 GB)
#   game/dev_hdd0/game/NPUA80638                      the 01.03 update (work/psn-update/NPUA80638)
#   game/dev_flash                                    PS3 firmware files (RPCS3's dev_flash)
#   ../inf2probe/inf2probe.nro                        the hardware probe (switch2/probe), when it is built
#
#   sdcard.sh <dir> [--program-only] [--game <NPUA80638 folder>] [--rpcs3 <RPCS3 folder>]
#   --program-only: the NROs, EBOOT.elf, env.txt and the probe only (for a new build; the game data stays)
# Copies never delete or overwrite game data already on the card; an interrupted copy is redone on the next run.
set -eu
R="$(cd "$(dirname "$(readlink -f "$0")")/../.." && pwd)"
[ $# -ge 1 ] || { sed -n '2,15p' "$0"; exit 2; }
ROOT="$1"; shift
command -v cygpath >/dev/null && ROOT="$(cygpath -u "$ROOT/")" && ROOT="${ROOT%/}"   # Git Bash: F: or F:\ -> /f
game="$R/../inFamous 2 Extracted/NPUA80638"
rpcs3="${RPCS3:-}"
only=0
while [ $# -gt 0 ]; do
    case "$1" in
        --program-only) only=1 ;;
        --game) game="$2"; shift ;;
        --rpcs3) rpcs3="$2"; shift ;;
        *) echo "unknown argument: $1"; exit 2 ;;
    esac
    shift
done
D="$ROOT/switch/infamous2-port"
O="$R/work/out-switch2"
fail() { echo "== FAILED: $*"; exit 1; }
[ -d "$ROOT" ] || fail "no $ROOT"
[ -f "$O/Infamous2Recomp.nro" ] || fail "no work/out-switch2/Infamous2Recomp.nro: run switch2/build.sh link first"
[ -f "$R/eboot/EBOOT_upd104.elf" ] || fail "no eboot/EBOOT_upd104.elf: run switch2/tools/prepare_psn.py first"
mkdir -p "$D/logs"
# The NROs go straight into switch/ (the program finds its folder by its fixed path, not the NRO's); copies an
# older layout left in the app folder are removed so the homebrew menu does not list each launcher twice.
mkdir -p "$ROOT/switch"
for n in Infamous2Recomp Infamous2Recomp-quiet Infamous2Recomp-fg Infamous2Recomp-fg-quiet; do
    [ -f "$O/$n.nro" ] && cp -f "$O/$n.nro" "$ROOT/switch/" && rm -f "$D/$n.nro"
done
cp -f "$R/eboot/EBOOT_upd104.elf" "$D/EBOOT.elf"
[ -f "$D/env.txt" ] || cat "$R/switch/env.txt.example" "$R/switch2/env-switch2.txt" > "$D/env.txt"
rm -f "$D/logs/cmd.txt"
P="$R/switch2/probe/inf2probe.nro"; [ -f "$P" ] || P="$R/../sdcard/switch/inf2probe/inf2probe.nro"
if [ -f "$P" ]; then mkdir -p "$ROOT/switch/inf2probe/logs"; cp -f "$P" "$ROOT/switch/inf2probe/"; echo "== probe: $ROOT/switch/inf2probe"; fi
echo "== program: $ROOT/switch/Infamous2Recomp*.nro ($(du -sh "$O/Infamous2Recomp.nro" | cut -f1)), data: $D"
[ $only = 1 ] && exit 0

PY=""; for c in python3 python; do "$c" -c "" 2>/dev/null && { PY=$c; break; }; done; [ -n "$PY" ] || fail "no Python"
sfo_ver() {   # sfo_ver <PARAM.SFO>: its APP_VER
    "$PY" -I -c '
import struct, sys
d = open(sys.argv[1], "rb").read(); ko, do, n = struct.unpack_from("<III", d, 8)
for i in range(n):
    kofs, fmt, ln, mx, dofs = struct.unpack_from("<HHIII", d, 20 + i * 16)
    if d[ko + kofs:d.index(b"\0", ko + kofs)] == b"APP_VER": print(d[do + dofs:do + dofs + ln].rstrip(b"\0").decode())
' "$1" 2>/dev/null
}
U="$R/work/psn-update/NPUA80638"
F="$rpcs3/dev_flash"
[ -f "$game/PARAM.SFO" ] && [ -d "$game/USRDIR" ] || fail "no NPUA80638 game folder at $game (give --game)"
[ "$(sfo_ver "$U/PARAM.SFO")" = "01.03" ] || fail "no 01.03 update in work/psn-update/NPUA80638: run switch2/tools/prepare_psn.py"
[ -f "$F/sys/external/liblv2.sprx" ] || fail "no firmware in $F (give --rpcs3 <RPCS3's folder>)"

copy() {   # copy <source dir> <destination dir>; skips one this script finished before, never deletes data there
    local src="$1" dst="$2" name parent
    name="$(basename "$dst")"; parent="$(dirname "$dst")"
    mkdir -p "$parent"
    if [ -e "$parent/.$name.done" ]; then echo "  skip $name (already copied)"; return; fi
    if [ -e "$dst" ]; then
        # There, but not finished by this script: a copy made by hand, or one holding save data. Left alone.
        echo "  skip $name (already there; delete $dst to have it copied again)"; return
    fi
    echo "  copying $name ($(du -sh "$src" | cut -f1)) ..."
    rm -rf "${parent:?}/.$name.part"   # only this script's own unfinished copy
    cp -r "$src" "$parent/.$name.part" && mv "$parent/.$name.part" "$dst" && touch "$parent/.$name.done"
}
copy "$F" "$D/game/dev_flash"
copy "$U" "$D/game/dev_hdd0/game/NPUA80638"
copy "$game" "$D/game/disc/PS3_GAME"
mkdir -p "$D/game/gamedata"
a=$(find "$game" -type f | wc -l); b=$(find "$D/game/disc/PS3_GAME" -type f | wc -l)
[ "$a" = "$b" ] || fail "the game copy holds $b files, the source $a: delete $D/game/disc/PS3_GAME and $D/game/disc/.PS3_GAME.done and run again"
echo "== SD card folder ready: $D (game files: $b)"
