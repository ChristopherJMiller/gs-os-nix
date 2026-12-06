#!/usr/bin/env python3
"""mmasm: the card engine's programs, rtl/mm/*.mm, into its ROM (docs/ED25519.md
"The engine").

The programs are data made from a readable source (spec section 5), never
hand-assembled bits. This reads the opcode numbers from rtl/mmengine.v's own
`localparam [5:0] OP_* = 6'dN` lines, so the two cannot disagree; assembles the
.mm files in order into one ROM -- an entry table (word p jumps to program p),
the code, then the constants; and writes rtl/mm/rom.vh, the ROM's contents as
Verilog statements that mmengine.v includes (a file the simulators and yosys
read when they compile, so no run of the model needs to find it).

It translates and lays out, nothing else: it computes no answer a test holds
anything to (D7).

  mmasm.py            assemble and compare with the committed rom.vh:
                      MM ROM OK, or MM ROM STALE and exit 1
  mmasm.py --write    assemble and write rom.vh

Source: `;` comments; `label:`; `.reg NAME N` (register N is the n words at
N << sh); `.const NAME WORDS VALUE` (an integer, hex or decimal, as WORDS
16-bit words least significant first; NAME is its ROM address, for LDK);
`.entry P LABEL` (program P starts at LABEL); instructions as in ED25519.md,
operands separated by commas.
"""
import argparse
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RTL = os.path.join(ROOT, "rtl", "mmengine.v")
SOURCES = ["rtl/mm/ed25519_verify.mm", "rtl/mm/rsa_pub.mm"]
OUT = "rtl/mm/rom.vh"
ROM_WORDS = 1024
ENTRIES = 16

# Operand shapes: which fields an opcode takes.
SHAPES = {
    "MUL": "dab", "ADD": "dab", "SUB": "dab",
    "MOV": "da", "EQ": "ab",
    "LDK": "dk", "LDW": "di16",
    "BT": "di12",
    "BTI": "d", "BSI": "d", "BCI": "d", "WIDTHR": "d", "SETM": "d",
    "LDI": "i12", "SETC": "i13", "VERD": "i8",
    "WIDTH": "w",
    "LOOPI": "j", "DJNZ": "j", "JMP": "j", "JT": "j", "JF": "j", "CALL": "j",
    "HALT": "", "RET": "", "LDIW": "", "SETCW": "", "INCC": "",
}


class AsmError(Exception):
    pass


def opcodes():
    with open(RTL) as f:
        text = f.read()
    ops = {m.group(1): int(m.group(2)) for m in re.finditer(r"\bOP_(\w+)\s*=\s*6'd(\d+)", text)}
    if set(ops) != set(SHAPES):
        raise AsmError(f"mmengine.v's opcodes {sorted(ops)} are not mmasm's {sorted(SHAPES)}")
    return ops


def integer(tok, where):
    try:
        return int(tok, 0)
    except ValueError:
        raise AsmError(f"{where}: not a number: {tok}")


def assemble(sources):
    ops = opcodes()
    regs, consts, labels, entries = {}, {}, {}, {}
    code = []           # (where, text, mnemonic, operands)
    data = []           # (name, words)
    for path in sources:
        with open(os.path.join(ROOT, path)) as f:
            for no, raw in enumerate(f, 1):
                where = f"{path}:{no}"
                line = raw.split(";", 1)[0].strip()
                while True:
                    m = re.match(r"^([A-Za-z_]\w*):\s*(.*)$", line)
                    if not m:
                        break
                    if m.group(1) in labels:
                        raise AsmError(f"{where}: label {m.group(1)} twice")
                    labels[m.group(1)] = ENTRIES + len(code)
                    line = m.group(2)
                if not line:
                    continue
                words = line.replace(",", " ").split()
                if words[0] == ".reg":
                    if len(words) != 3:
                        raise AsmError(f"{where}: .reg NAME N")
                    n = integer(words[2], where)
                    if not 0 <= n <= 255 or words[1] in regs:
                        raise AsmError(f"{where}: register {words[1]} {n}")
                    regs[words[1]] = n
                elif words[0] == ".const":
                    if len(words) != 4:
                        raise AsmError(f"{where}: .const NAME WORDS VALUE")
                    nw, v = integer(words[2], where), integer(words[3], where)
                    if v < 0 or v >> (16 * nw) or words[1] in consts:
                        raise AsmError(f"{where}: constant {words[1]} does not fit {nw} words")
                    consts[words[1]] = len(data)
                    data.append((words[1], [(v >> (16 * i)) & 0xFFFF for i in range(nw)]))
                elif words[0] == ".entry":
                    if len(words) != 3:
                        raise AsmError(f"{where}: .entry P LABEL")
                    p = integer(words[1], where)
                    if not 0 <= p < ENTRIES or p in entries:
                        raise AsmError(f"{where}: entry {p}")
                    entries[p] = (words[2], where)
                elif words[0].upper() in SHAPES:
                    code.append((where, line, words[0].upper(), words[1:]))
                else:
                    raise AsmError(f"{where}: what is {words[0]}?")

    # Constants after the code, in the order they were declared.
    at, data_at = ENTRIES + len(code), {}
    for name, ws in data:
        data_at[name] = at
        at += len(ws)
    if at > ROM_WORDS:
        raise AsmError(f"{at} words do not fit the ROM's {ROM_WORDS}")

    def reg(tok, where):
        if tok not in regs:
            raise AsmError(f"{where}: no register {tok}")
        return regs[tok]

    def imm(tok, bits, where):
        v = integer(tok, where)
        if not 0 <= v < (1 << bits):
            raise AsmError(f"{where}: {tok} does not fit {bits} bits")
        return v

    def target(tok, where):
        if tok not in labels:
            raise AsmError(f"{where}: no label {tok}")
        return labels[tok]

    rom = []            # (word, comment)
    for p in range(ENTRIES):
        if p in entries:
            name, where = entries[p]
            rom.append(((ops["JMP"] << 26) | target(name, where), f"program {p}: JMP {name}"))
        else:
            rom.append((ops["HALT"] << 26, f"program {p}: none (HALT)"))
    for where, text, mn, args in code:
        shape = SHAPES[mn]
        want = {"dab": 3, "da": 2, "ab": 2, "dk": 2, "di16": 2, "di12": 2, "d": 1, "i12": 1,
                "i13": 1, "i8": 1, "w": 2, "j": 1, "": 0}[shape]
        if len(args) != want:
            raise AsmError(f"{where}: {mn} takes {want} operands")
        w = ops[mn] << 26
        if shape == "dab":
            w |= reg(args[0], where) << 16 | reg(args[1], where) << 8 | reg(args[2], where)
        elif shape == "da":
            w |= reg(args[0], where) << 16 | reg(args[1], where) << 8
        elif shape == "ab":
            w |= reg(args[0], where) << 8 | reg(args[1], where)
        elif shape == "dk":
            if args[1] not in data_at:
                raise AsmError(f"{where}: no constant {args[1]}")
            w |= reg(args[0], where) << 16 | data_at[args[1]]
        elif shape == "di16":
            w |= reg(args[0], where) << 16 | imm(args[1], 16, where)
        elif shape == "di12":
            w |= reg(args[0], where) << 16 | imm(args[1], 12, where)
        elif shape == "d":
            w |= reg(args[0], where) << 16
        elif shape in ("i12", "i13", "i8"):
            w |= imm(args[0], int(shape[1:]), where)
        elif shape == "w":
            n, s = imm(args[0], 9, where), imm(args[1], 4, where)
            if not 1 <= n <= 256:
                raise AsmError(f"{where}: a width of {n} words")
            w |= s << 12 | n
        elif shape == "j":
            w |= target(args[0], where)
        rom.append((w, f"{where.split('/')[-1]}: {text}"))
    for name, ws in data:
        for i, v in enumerate(ws):
            rom.append((v, f"{name} word {i}"))
    return rom, len(code), sum(len(ws) for _, ws in data)


def render(rom, ncode, ndata):
    out = [
        "// rtl/mm/rom.vh -- the engine's ROM, generated by scripts/mmasm.py from",
        "// " + " and ".join(SOURCES) + "; do not edit.",
        "// `just mm-rom` fails if it is not a fresh assembly; `just mm-rom --write` makes it.",
        f"// {len(rom)} of {ROM_WORDS} words: {ENTRIES} entries, {ncode} instructions, {ndata} constant words.",
    ]
    for a, (w, c) in enumerate(rom):
        out.append(f"        rom[{a:4d}] = 32'h{w:08x};  // {c}")
    return "\n".join(out) + "\n"


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--write", action="store_true", help="write rtl/mm/rom.vh")
    args = ap.parse_args()
    try:
        rom, ncode, ndata = assemble(SOURCES)
    except AsmError as e:
        print(f"mmasm: {e}")
        sys.exit(1)
    text = render(rom, ncode, ndata)
    path = os.path.join(ROOT, OUT)
    summary = f"{len(rom)} of {ROM_WORDS} words ({ncode} instructions, {ndata} constant words)"
    if args.write:
        with open(path, "w") as f:
            f.write(text)
        print(f"mmasm: wrote {OUT}, {summary}")
        return
    try:
        with open(path) as f:
            old = f.read()
    except FileNotFoundError:
        old = None
    if old != text:
        print(f"MM ROM STALE: {OUT} is not a fresh assembly of {' '.join(SOURCES)}"
              " -- `just mm-rom --write`")
        sys.exit(1)
    print(f"MM ROM OK: {OUT} is a fresh assembly, {summary}")


if __name__ == "__main__":
    main()
