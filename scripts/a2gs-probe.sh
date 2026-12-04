#!/usr/bin/env bash
# What plan 2 needs to know (docs/EMULATOR.md, "For plan 2"):
#  - what GS/OS gives a program: target/a2gs/probe.c, run at boot from its own
#    disk (.#a2gs-disk-probe) by tests/a2gs/probe.a2gs, its screen printed;
#  - the boot disk's room: GS/OS 6.0.4's System.Disk with the Finder,
#    BASIC.System, Icons and CDevs deleted, and whether the VM's load file
#    (target/build/cvm.omf, from `just cvm`) then fits on it.
# Exits 77 (skipped) without Apple's ROM in the Nix store, before the room is
# measured (that part needs no ROM, but is reported with the rest).
set -uo pipefail

SKIP=77
OUT=${OUT:-target/build/a2gs-probe}
NAME=a2gs-probe

mkdir -p target/build "$OUT"
if ! nix build .#apple2gs-roms --no-link 2>target/build/a2gs-rom.err; then
    sed -n '/is not in the Nix store/,/Route 3/p' target/build/a2gs-rom.err >&2
    echo "A2GS-PROBE SKIP: the apple2gs ROM is not in the Nix store" >&2
    exit $SKIP
fi
rm -f target/build/a2gs-rom.err
A2GS=$(nix build .#a2gs --no-link --print-out-paths)/bin/a2gs || { echo "A2GS-PROBE FAIL: cannot build .#a2gs" >&2; exit 1; }
DISK=$(nix build .#a2gs-disk-probe --no-link --print-out-paths)/boot.po || { echo "A2GS-PROBE FAIL: cannot build .#a2gs-disk-probe" >&2; exit 1; }

"$A2GS" start --name "$NAME" --disk "$DISK" || { echo "A2GS-PROBE FAIL: the machine did not start" >&2; exit 1; }
"$A2GS" run --name "$NAME" --out "$OUT" tests/a2gs/probe.a2gs
rc=$?
[ $rc = 0 ] || "$A2GS" log --name "$NAME" >&2
"$A2GS" stop --name "$NAME"
cat "$OUT/transcript.txt"
[ $rc = 0 ] || { echo "A2GS-PROBE FAIL: tests/a2gs/probe.a2gs" >&2; exit 1; }

# The room: the release's disk, trimmed, then the VM's load file added.
just cvm > "$OUT/cvm.log" 2>&1 || { tail "$OUT/cvm.log"; echo "A2GS-PROBE FAIL: just cvm" >&2; exit 1; }
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cp "$(nix build .#gsos-604 --no-link --print-out-paths)/System.Disk.po" "$work/room.po"
chmod +w "$work/room.po"
free() { cadius CATALOG "$work/room.po" | sed -n 's/.*Free : *\([0-9]*\).*/\1/p'; }
echo "room: the release's System.Disk: $(free) blocks free"
cadius DELETEFILE "$work/room.po" /System.Disk/System/Start --quiet
echo "room: without the Finder: $(free) blocks free"
cadius DELETEFILE "$work/room.po" /System.Disk/BASIC.System --quiet
cadius DELETEFOLDER "$work/room.po" /System.Disk/Icons --quiet
cadius DELETEFOLDER "$work/room.po" /System.Disk/System/CDevs --quiet
echo "room: without BASIC.System, Icons and CDevs too: $(free) blocks free"
cp target/build/cvm.omf "$work/Start#B3DB03"
size=$(stat -c %s target/build/cvm.omf)
# Read back, not trusted: on this disk cadius 1.4.5 wrote 404 of the file's
# 520 blocks, listed it whole and reported no error (docs/EMULATOR.md).
mkdir -p "$work/back"
cadius ADDFILE "$work/room.po" /System.Disk/System "$work/Start#B3DB03" > "$work/add.log" 2>&1
cadius EXTRACTFILE "$work/room.po" /System.Disk/System/Start "$work/back/" > "$work/extract.log" 2>&1
if cmp -s target/build/cvm.omf "$work/back/Start#B3DB03"; then
    echo "room: the VM's load file ($size bytes) fits, as Start, and reads back exact: $(free) blocks free after"
else
    echo "room: the VM's load file ($size bytes), added as Start, does not read back exact:" \
         "$(cmp target/build/cvm.omf "$work/back/Start#B3DB03" 2>&1 | head -1); $(free) blocks free after"
fi
echo "A2GS-PROBE OK: $OUT/transcript.txt, $OUT/probe.png"
