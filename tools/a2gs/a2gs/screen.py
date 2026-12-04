"""The IIgs text screen, read out of memory (Lua's `screen` verb).

Text page 1 is $0400-$07FF, shadowed to bank $E0 (main) and, for 80
columns, bank $E1 (aux). Row r starts at 0x80 * (r % 8) + 0x28 * (r // 8);
each row is 40 bytes. In 80 columns, even columns come from aux and odd ones
from main. Characters are the Apple II video set: the high bit set is
normal video; $00-$3F inverse; $40-$7F flashing, or MouseText with ALTCHAR.
"""
from __future__ import annotations

ROWS = 24
COLS = 40
MOUSETEXT = "░"


def row_offset(r: int) -> int:
    return 0x80 * (r % 8) + 0x28 * (r // 8)


def char_of(b: int, altchar: bool) -> str:
    if b >= 0xA0:
        return chr(b - 0x80)
    if b >= 0x80:
        return chr(b - 0x40)
    if b < 0x20:
        return chr(b + 0x40)
    if b < 0x40:
        return chr(b)
    if b < 0x60:
        return MOUSETEXT if altchar else chr(b)
    return chr(b)


def decode_text(main: bytes, aux: bytes, col80: bool, altchar: bool) -> list[str]:
    rows = []
    for r in range(ROWS):
        o = row_offset(r)
        if col80:
            rows.append("".join(char_of(page[o + c], altchar)
                                for c in range(COLS) for page in (aux, main)))
        else:
            rows.append("".join(char_of(main[o + c], altchar) for c in range(COLS)))
    return rows


# The switch bytes, in the order Lua's `screen` sends them after the two pages:
# $C01A TEXT, $C01F 80COL, $C01E ALTCHAR, $C01C PAGE2 (bit 7 each), $C029 NEWVIDEO.
TEXT, COL80, ALTCHAR, PAGE2, NEWVIDEO = range(5)


def mode_of(switches: bytes) -> str:
    if switches[NEWVIDEO] & 0x80:
        return "shr"
    if switches[TEXT] & 0x80:
        return "text80" if switches[COL80] & 0x80 else "text40"
    return "graphics"
