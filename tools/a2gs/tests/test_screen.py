"""Reading the IIgs text screen out of memory (screen.py)."""
from a2gs.screen import char_of, decode_text, mode_of, row_offset

BLANK = bytes([0xA0]) * 1024


def _put(page: bytearray, off: int, data: bytes) -> None:
    page[off:off + len(data)] = data


def test_banner_40col():
    main = bytearray(BLANK)
    _put(main, 15, bytes([0xC1, 0xF0, 0xF0, 0xEC, 0xE5, 0xA0, 0xC9, 0xC9, 0xE7, 0xF3]))
    rows = decode_text(bytes(main), BLANK, col80=False, altchar=False)
    assert len(rows) == 24
    assert rows[0] == " " * 15 + "Apple IIgs" + " " * 15
    assert all(r == " " * 40 for r in rows[1:])


def test_80col_interleave():
    main, aux = bytearray(BLANK), bytearray(BLANK)
    aux[0], main[0] = 0xC1, 0xC2
    rows = decode_text(bytes(main), bytes(aux), col80=True, altchar=False)
    assert len(rows[0]) == 80
    assert rows[0].startswith("AB ")


def test_row_addresses():
    assert [row_offset(r) for r in (0, 1, 8, 23)] == [0x000, 0x080, 0x028, 0x3D0]
    main = bytearray(BLANK)
    for r in (0, 1, 8, 23):
        main[row_offset(r)] = 0xB0 + r % 10      # the row's last digit, normal video
    rows = decode_text(bytes(main), BLANK, col80=False, altchar=False)
    assert [rows[r][0] for r in (0, 1, 8, 23)] == ["0", "1", "8", "3"]


def test_char_map():
    assert char_of(0x01, altchar=False) == "A"     # inverse
    assert char_of(0x41, altchar=True) == "░"      # MouseText
    assert char_of(0x41, altchar=False) == "A"     # flashing
    assert char_of(0xE1, altchar=False) == "a"
    assert char_of(0x81, altchar=False) == "A"     # normal, control range
    assert char_of(0x20, altchar=False) == " "
    assert char_of(0x7B, altchar=False) == "{"


def test_mode_of():
    # TEXT, 80COL, ALTCHAR, PAGE2 (bit 7 each), then NEWVIDEO
    assert mode_of(bytes([0x00, 0x00, 0x00, 0x00, 0x80])) == "shr"
    assert mode_of(bytes([0x80, 0x80, 0x00, 0x00, 0x00])) == "text80"
    assert mode_of(bytes([0x80, 0x00, 0x00, 0x00, 0x00])) == "text40"
    assert mode_of(bytes([0x00, 0x00, 0x00, 0x00, 0x00])) == "graphics"
