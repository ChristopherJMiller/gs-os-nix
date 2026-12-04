#!/usr/bin/env bash
# The proof program (target/a2gs/proof.c) on the emulated IIgs (docs/RUNNING.md,
# Route 3): GS/OS boots its disk (.#a2gs-disk-proof) and runs it in the
# Finder's place. tests/a2gs/proof.a2gs with the card in slot 4, then
# tests/a2gs/proof-nocard.a2gs with no card. Exits 77 (skipped) without
# Apple's ROM in the Nix store (nix/pkgs/apple2gs-roms.nix).
set -uo pipefail

SKIP=77
OUT=${OUT:-target/build/a2gs-proof}

mkdir -p target/build
if ! nix build .#apple2gs-roms --no-link 2>target/build/a2gs-rom.err; then
    sed -n '/is not in the Nix store/,/Route 3/p' target/build/a2gs-rom.err >&2
    echo "A2GS-PROOF SKIP: the apple2gs ROM is not in the Nix store" >&2
    exit $SKIP
fi
rm -f target/build/a2gs-rom.err
A2GS=$(nix build .#a2gs --no-link --print-out-paths)/bin/a2gs || { echo "A2GS-PROOF FAIL: cannot build .#a2gs" >&2; exit 1; }
DISK=$(nix build .#a2gs-disk-proof --no-link --print-out-paths)/boot.po || { echo "A2GS-PROOF FAIL: cannot build .#a2gs-disk-proof" >&2; exit 1; }

# run NAME SCRIPT [start options]: a fresh session, the script, the session stopped
run() {
    local name=$1 script=$2; shift 2
    local t0=$SECONDS rc
    "$A2GS" start --name "$name" --disk "$DISK" "$@" || { echo "A2GS-PROOF FAIL: $name did not start" >&2; return 1; }
    "$A2GS" run --name "$name" --out "$OUT/$name" "$script"
    rc=$?
    [ $rc = 0 ] || "$A2GS" log --name "$name" >&2
    "$A2GS" status --name "$name" | grep '"time"'
    "$A2GS" stop --name "$name"
    cat "$OUT/$name/transcript.txt"
    echo "$name: $((SECONDS - t0)) s"
    return $rc
}

run a2gs-proof tests/a2gs/proof.a2gs || { echo "A2GS-PROOF FAIL: tests/a2gs/proof.a2gs" >&2; exit 1; }
run a2gs-proof-nocard tests/a2gs/proof-nocard.a2gs --no-card || { echo "A2GS-PROOF FAIL: tests/a2gs/proof-nocard.a2gs" >&2; exit 1; }
echo "A2GS-PROOF OK: $OUT/a2gs-proof/proof.png, $OUT/a2gs-proof-nocard/proof-nocard.png"
