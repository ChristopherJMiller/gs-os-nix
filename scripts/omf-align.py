#!/usr/bin/env python3
"""Mark one segment of an OMF load file as aligned: set its ALIGN and BANKSIZE.

    omf-align.py IN OUT SEGNAME ALIGN      e.g. probe probe.out '~ARRAYS' 0x10000
    omf-align.py --selftest

ORCA's linker gives a zero-filled array a segment of its own (~ARRAYS) but no
alignment; the System Loader reads ALIGN and BANKSIZE from the segment's
header (Apple IIgs OMF v2). The file must have no ~ExpressLoad segment (link
with `orcalink -X`): ExpressLoad's table describes the segments as linked,
and the Loader trusts it. Used by .#a2gs-probe (target/a2gs/probe.c).
"""
import struct
import sys

# OMF v2 segment header offsets
BYTECNT, BANKSIZE, ALIGN, LABLEN, DISPNAME = 0, 16, 28, 13, 40


def segments(data: bytes):
    """(offset, name) of each segment."""
    off = 0
    while off < len(data):
        bytecnt, = struct.unpack_from("<I", data, off + BYTECNT)
        if bytecnt == 0:
            raise ValueError(f"a segment of 0 bytes at {off}")
        dispname, = struct.unpack_from("<H", data, off + DISPNAME)
        p = off + dispname + 10                     # past LOADNAME
        lablen = data[off + LABLEN]
        if lablen == 0:
            name = data[p + 1:p + 1 + data[p]]
        else:
            name = data[p:p + lablen]
        yield off, name.decode("latin1").rstrip()
        off += bytecnt


def align(data: bytes, segname: str, value: int) -> bytes:
    segs = list(segments(data))
    names = [n for _, n in segs]
    if "~ExpressLoad" in names:
        raise ValueError("the file has an ~ExpressLoad segment: link with orcalink -X")
    hits = [off for off, n in segs if n == segname]
    if len(hits) != 1:
        raise ValueError(f"{len(hits)} segments named {segname!r}; the file has {names}")
    out = bytearray(data)
    struct.pack_into("<I", out, hits[0] + BANKSIZE, value)
    struct.pack_into("<I", out, hits[0] + ALIGN, value)
    return bytes(out)


def _segment(name: str, body: bytes = b"\x00") -> bytes:
    """A minimal v2 segment, its name length-prefixed (LABLEN 0, as the
    linker writes ~ExpressLoad's), for the self-test."""
    head = bytearray(44)
    head[15] = 2                                    # VERSION
    struct.pack_into("<H", head, DISPNAME, 44)
    struct.pack_into("<H", head, 42, 44 + 10 + 1 + len(name))  # DISPDATA
    seg = bytes(head) + b" " * 10 + bytes([len(name)]) + name.encode() + body
    return struct.pack("<I", len(seg)) + seg[4:]


def selftest() -> None:
    f = _segment("") + _segment("~ARRAYS") + _segment("~GLOBALS")
    g = align(f, "~ARRAYS", 0x10000)
    (o1, _), (o2, n2), (o3, _) = segments(g)
    assert n2 == "~ARRAYS"
    assert struct.unpack_from("<II", g, o2 + BANKSIZE)[0] == 0x10000
    assert struct.unpack_from("<I", g, o2 + ALIGN)[0] == 0x10000
    assert g[o1:o2] == f[o1:o2] and g[o3:] == f[o3:]
    for bad, why in ((_segment("~ExpressLoad") + f, "ExpressLoad"), (f + _segment("~ARRAYS"), "2 segments")):
        try:
            align(bad, "~ARRAYS", 0x10000)
        except ValueError as e:
            assert why in str(e), e
        else:
            raise AssertionError(f"accepted a file with {why}")
    print("omf-align selftest: ok")


def main(argv: list[str]) -> int:
    if argv[1:] == ["--selftest"]:
        selftest()
        return 0
    if len(argv) != 5:
        print(__doc__, file=sys.stderr)
        return 2
    src, dst, name, value = argv[1:]
    try:
        out = align(open(src, "rb").read(), name, int(value, 0))
    except ValueError as e:
        print(f"omf-align: {src}: {e}", file=sys.stderr)
        return 1
    open(dst, "wb").write(out)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
