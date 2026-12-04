#!/usr/bin/env bash
# The harness against a live machine (docs/RUNNING.md, Route 3): the self-test
# script (tools/a2gs/selftest.a2gs) on a fresh session, then the live tests
# (tools/a2gs/tests/test_live.py: MAME dying, a wait past its wall-clock cap,
# two sessions with one name). Exits 77 (skipped) without Apple's ROM in the
# Nix store (nix/pkgs/apple2gs-roms.nix), as a2gs-boot.sh does.
set -uo pipefail

SKIP=77
OUT=${OUT:-target/build/a2gs-selftest}
NAME=${NAME:-a2gs-selftest}

mkdir -p target/build
if ! ROMS=$(nix build .#apple2gs-roms --no-link --print-out-paths 2>target/build/a2gs-rom.err); then
    sed -n '/is not in the Nix store/,/Route 3/p' target/build/a2gs-rom.err >&2
    echo "A2GS-SELFTEST SKIP: the apple2gs ROM is not in the Nix store" >&2
    exit $SKIP
fi
rm -f target/build/a2gs-rom.err
A2GS=$(nix build .#a2gs --no-link --print-out-paths)/bin/a2gs || { echo "A2GS-SELFTEST FAIL: cannot build .#a2gs" >&2; exit 1; }

"$A2GS" start --name "$NAME" || { echo "A2GS-SELFTEST FAIL: the machine did not start" >&2; exit 1; }
"$A2GS" run --name "$NAME" --out "$OUT" tools/a2gs/selftest.a2gs
rc=$?
[ $rc = 0 ] || "$A2GS" log --name "$NAME" >&2
"$A2GS" stop --name "$NAME"
cat "$OUT/transcript.txt"
[ $rc = 0 ] || { echo "A2GS-SELFTEST FAIL: tools/a2gs/selftest.a2gs" >&2; exit 1; }

# The live tests start their own sessions through python3 -m a2gs, with what
# bin/a2gs would give them.
export A2GS_LIVE=1 PYTHONPATH=tools/a2gs
export A2GS_MAME="$(nix build .#mame-a2nix --no-link --print-out-paths)/bin/mame"
export A2GS_ROMPATH="$ROMS"
export A2GS_LUA="$PWD/tools/a2gs/harness.lua"
export A2GS_DISK="$(nix build .#a2gs-disk-finder --no-link --print-out-paths)/boot.po"
python3 -m pytest -q -p no:cacheprovider tools/a2gs/tests/test_live.py || { echo "A2GS-SELFTEST FAIL: test_live.py" >&2; exit 1; }
echo "A2GS-SELFTEST OK: $OUT/transcript.txt, $OUT/banner.png, $OUT/finder.png"
