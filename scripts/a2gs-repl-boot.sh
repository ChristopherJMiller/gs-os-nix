#!/usr/bin/env bash
# The IIgs boots into our REPL (docs/RUNNING.md, Route 3; plan 2, Task 9):
# GS/OS boots .#a2gs-disk-repl, its Start (target/a2gs/launch.c) launches
# /A2NIX/CVM from .#a2gs-disk-vm in the second drive, and the VM answers at
# .CONSOLE. tests/a2gs/repl-boot.a2gs with the card in slot 4, then again with
# no card (the hash on the CPU); then the launcher's two refusals:
# tests/a2gs/repl-nodisk.a2gs with no second disk, tests/a2gs/repl-nofile.a2gs
# with a volume A2NIX that has no CVM. Exits 77 (skipped) without Apple's ROM
# in the Nix store (nix/pkgs/apple2gs-roms.nix).
set -uo pipefail

SKIP=77
OUT=${OUT:-target/build/a2gs-repl-boot}

mkdir -p target/build
if ! nix build .#apple2gs-roms --no-link 2>target/build/a2gs-rom.err; then
    sed -n '/is not in the Nix store/,/Route 3/p' target/build/a2gs-rom.err >&2
    echo "A2GS-REPL-BOOT SKIP: the apple2gs ROM is not in the Nix store" >&2
    exit $SKIP
fi
rm -f target/build/a2gs-rom.err
A2GS=$(nix build .#a2gs --no-link --print-out-paths)/bin/a2gs || { echo "A2GS-REPL-BOOT FAIL: cannot build .#a2gs" >&2; exit 1; }
BOOT=$(nix build .#a2gs-disk-repl --no-link --print-out-paths)/boot.po || { echo "A2GS-REPL-BOOT FAIL: cannot build .#a2gs-disk-repl" >&2; exit 1; }
VM=$(nix build .#a2gs-disk-vm --no-link --print-out-paths)/volume.po || { echo "A2GS-REPL-BOOT FAIL: cannot build .#a2gs-disk-vm" >&2; exit 1; }
CADIUS=$(nix build .#cadius --no-link --print-out-paths)/bin/cadius || { echo "A2GS-REPL-BOOT FAIL: cannot build .#cadius" >&2; exit 1; }
mkdir -p "$OUT"
rm -f "$OUT/nocvm.po"
"$CADIUS" CREATEVOLUME "$OUT/nocvm.po" A2NIX 800KB --quiet >/dev/null || { echo "A2GS-REPL-BOOT FAIL: cannot make a volume with no CVM" >&2; exit 1; }

# run NAME SCRIPT [start options]: a fresh session, the script, the session stopped
run() {
    local name=$1 script=$2; shift 2
    local t0=$SECONDS rc
    "$A2GS" start --name "$name" "$@" || { echo "A2GS-REPL-BOOT FAIL: $name did not start" >&2; return 1; }
    "$A2GS" run --name "$name" --out "$OUT/$name" "$script"
    rc=$?
    [ $rc = 0 ] || "$A2GS" log --name "$name" >&2
    "$A2GS" status --name "$name" | grep '"time"'
    "$A2GS" stop --name "$name"
    cat "$OUT/$name/transcript.txt"
    echo "$name: $((SECONDS - t0)) s"
    return $rc
}

run a2gs-repl tests/a2gs/repl-boot.a2gs --disk "$BOOT" --disk "$VM" ||
    { echo "A2GS-REPL-BOOT FAIL: tests/a2gs/repl-boot.a2gs" >&2; exit 1; }
run a2gs-repl-nocard tests/a2gs/repl-boot.a2gs --disk "$BOOT" --disk "$VM" --no-card ||
    { echo "A2GS-REPL-BOOT FAIL: tests/a2gs/repl-boot.a2gs, no card" >&2; exit 1; }
run a2gs-repl-nodisk tests/a2gs/repl-nodisk.a2gs --disk "$BOOT" ||
    { echo "A2GS-REPL-BOOT FAIL: tests/a2gs/repl-nodisk.a2gs" >&2; exit 1; }
run a2gs-repl-nofile tests/a2gs/repl-nofile.a2gs --disk "$BOOT" --disk "$OUT/nocvm.po" ||
    { echo "A2GS-REPL-BOOT FAIL: tests/a2gs/repl-nofile.a2gs" >&2; exit 1; }
run a2gs-repl-lowmem tests/a2gs/repl-lowmem.a2gs --disk "$BOOT" --disk "$VM" --ram 1M ||
    { echo "A2GS-REPL-BOOT FAIL: tests/a2gs/repl-lowmem.a2gs" >&2; exit 1; }
echo "A2GS-REPL-BOOT OK: $OUT/a2gs-repl/answers.png, $OUT/a2gs-repl-nocard/answers.png," \
     "$OUT/a2gs-repl-nodisk/nodisk.png, $OUT/a2gs-repl-nofile/nofile.png, $OUT/a2gs-repl-lowmem/lowmem.png"
