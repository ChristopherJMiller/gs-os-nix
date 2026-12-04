#!/usr/bin/env bash
# The emulated IIgs boots (docs/RUNNING.md, Route 3): GS/OS 6.0.4 to the
# Finder, the card readable in slot 4 ($C0C1 reads its ID, $A2, as card.c's
# card_find expects), and a screenshot of the desktop.
#
# The IIgs sends slot 4's I/O ($C0C0-$C0CF) to the card only when the slot is
# set to "Your Card" (bit 4 of $C02D, from the Control Panel's battery RAM);
# out of the box it is the internal mouse port, and $C0C1 is the floating bus
# (docs/EMULATOR.md). This check says which it found, then sets the bit as
# the Control Panel would, so it tests the card, not the setting.
#
# Needs Apple's ROM in the Nix store, which this repository neither ships nor
# points to (DECISIONS.md D13; nix/pkgs/apple2gs-roms.nix). Without it this
# exits 77 (skipped), as scripts/run-m2.sh does, never 1.
set -uo pipefail

SKIP=77
SHOT=${SHOT:-target/build/a2gs-finder.png}
NAME=${NAME:-a2gs-boot}

mkdir -p target/build
ROMERR=target/build/a2gs-rom.err
if ! nix build .#apple2gs-roms --no-link 2>"$ROMERR" ; then
    sed -n '/is not in the Nix store/,/Route 3/p' "$ROMERR" >&2
    echo "A2GS-BOOT SKIP: the apple2gs ROM is not in the Nix store" >&2
    exit $SKIP
fi
rm -f "$ROMERR"
A2GS=$(nix build .#a2gs --no-link --print-out-paths)/bin/a2gs || { echo "A2GS-BOOT FAIL: cannot build .#a2gs" >&2; exit 1; }

fail() { echo "A2GS-BOOT FAIL: $*" >&2; "$A2GS" log --name "$NAME" >&2; "$A2GS" stop --name "$NAME" >/dev/null 2>&1; exit 1; }

"$A2GS" start --name "$NAME" || fail "the machine did not start"
"$A2GS" sleep --name "$NAME" 100 || fail "the machine did not run 100 emulated seconds"
slots=$("$A2GS" peek --name "$NAME" 0xE0C02D) || fail "cannot read \$C02D"
if (( 0x$slots & 0x10 )); then
    echo "slot 4 is set to Your Card (\$C02D = \$$slots)"
else
    echo "slot 4 is set to the internal port (\$C02D = \$$slots): setting it to Your Card"
    "$A2GS" poke --name "$NAME" 0xE0C02D "$(printf '%02X' $(( 0x$slots | 0x10 )))" || fail "cannot write \$C02D"
fi
id=$("$A2GS" peek --name "$NAME" 0xE0C0C1) || fail "cannot read the card's ID"
"$A2GS" shot --name "$NAME" "$SHOT" || fail "no screenshot of the Finder"
"$A2GS" stop --name "$NAME"
[ "$id" = "A2" ] || { echo "A2GS-BOOT FAIL: the card's ID at \$E0C0C1 is $id, want A2" >&2; exit 1; }
echo "A2GS-BOOT OK: the card answers A2 in slot 4; the Finder in $SHOT"
