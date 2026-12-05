#!/usr/bin/env python3
"""bank-gate: where the VM's code and data land, made mechanical (STATUS.md
"The main segment", VM.md "Memory map", DECISIONS.md D31 and D34).

The VM is a GS/OS load file (plan 2): its main segment -- ORCA/C's blank
segment, the code no `segment` names, every global and static, and every
runtime routine the code links -- goes where GS/OS's Loader puts it, and the
data bank is set to it (main.c vm_entry). Five rules, read from what the
linker produced (the load file, and its `+S` symbol table, orcabuild's .sym):

  1. The main segment's size is a ratchet: it must EQUAL the number committed
     in target/vm/bank0.txt. Growth and shrinkage alike are accounted for in
     the commit that causes them (--update rewrites the file), so the diff
     shows every byte of the segment that holds the core's globals.
  2. Every ORCA/C runtime helper or libc routine linked into the main segment
     must be on the allowlist in the same file. A struct copy links ~MOVE, a
     variable left shift ~SHIFTLEFT, a 64-bit divide ~UDIV8: each fails here,
     named with its size and the usual cause.
  3. Every other symbol in the main segment -- main.c's functions and every
     global and static -- is in the same file's ledger, with its size. The
     diff that grows the segment says which symbol grew, and a function that
     lands there from a file with no `segment` (which c-lint refuses first)
     is named.
  4. The C stack is a bank-0 block the VM asks for (D31, plan 2): vm.h's
     STACK_WANT, STACK_LEAST and STACK_MARGIN equal a2min's copies
     (sim/a2min.cpp).
  5. The load file holds code and the main segment only: every other segment
     is code. The globals are addressed through the data bank, which is the
     main segment's; a data segment of its own would be somewhere else.
  (Bank 0's own room went with Task 7: the program is no longer there. And
  no code in the banks the VM used for data went with Task 3: the regions
  are whatever the Memory Manager grants, around the code.)

usage: bank-gate.py CVM.omf CVM.sym BANK0.txt [--update]
       bank-gate.py --self-test CVM.omf CVM.sym BANK0.txt
From the repo root: rule 4 reads target/vm/c/vm.h and sim/a2min.cpp.
"""
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile

VMH, A2MIN = "target/vm/c/vm.h", "sim/a2min.cpp"
HINT = {"~MOVE": "a struct assignment or a struct passed by value",
        "~SHIFTLEFT": "a variable left shift (shift by constants, or BYTE_OF)",
        "~SHIFTRIGHT": "an unsigned variable right shift",
        "~UDIV8": "a 64-bit / or %", "~SDIV8": "a signed 64-bit / or %",
        "~SHL4": "a 32-bit << (BYTE_OF/HI16)", "~LSHR4": "a 32-bit >> (BYTE_OF/HI16)"}
NOT_ROUTINES = {"~GLOBALS", "~ARRAYS"}      # linker-made segments, not code
LIBC = {"memcpy", "memcmp", "memset", "memset_explicit", "memmove", "setjmp", "longjmp",
        "strlen", "strcmp", "strcpy", "malloc", "free", "printf", "sprintf"}


def segments(omfp):
    """The load file's segments, as the Loader reads them (sim/omf_load.h):
    (number, kind, length, name), ExpressLoad's left out."""
    d, off, segs = open(omfp, "rb").read(), 0, []
    while off + 0x30 <= len(d):
        bytecnt, _, length = struct.unpack_from("<III", d, off)
        lablen, numlen, version = d[off + 0x0D], d[off + 0x0E], d[off + 0x0F]
        if numlen != 4 or version != 2 or bytecnt == 0:
            raise SystemExit(f"{omfp}: not an OMF v2 load file at offset {off}")
        kind, = struct.unpack_from("<H", d, off + 0x14)
        num, = struct.unpack_from("<H", d, off + 0x22)
        p = off + struct.unpack_from("<H", d, off + 0x28)[0] + 10
        n = lablen or d[p]
        name = d[p + (0 if lablen else 1):][:n].decode("latin-1").strip()
        if not (name.lower() == "~expressload" and kind & 0x1F == 0x01):
            segs.append((num, kind, length, name))
        off += bytecnt
    return segs


def table(symp):
    """The linker's +S table: (segment, offset, name) for every entry."""
    out, inside = [], False
    for l in open(symp):
        if "Global symbol table" in l:
            inside = True
            continue
        if not inside:
            continue
        f = l.split()
        while len(f) >= 5:                  # two entries a line: OFFSET G|P SEG 00 NAME
            off, gp, seg, _, name = f[:5]
            if len(off) != 8 or gp not in ("G", "P"):
                break
            out.append((int(seg, 16), int(off, 16), name))
            f = f[5:]
    return out


def measure(omfp, symp):
    """The main segment's size and number, its runtime routines and its other
    symbols (name -> bytes, to the next symbol), and every segment."""
    segs = segments(omfp)
    if not segs:
        raise SystemExit(f"{omfp}: no segments")
    main, _, b0, _ = segs[0]                # the blank segment, the Loader's first
    syms = sorted((o, n) for s, o, n in table(symp) if s == main)
    lib, ledger = {}, {}
    for i, (a, n) in enumerate(syms):
        if n in NOT_ROUTINES:
            continue
        size = next((b for b, _ in syms[i + 1:] if b > a), b0) - a
        if n.startswith("~") or n in LIBC:
            lib[n] = size
        else:
            ledger[n] = size
    return b0, main, lib, ledger, segs


def read_budget(budp):
    budget, allowed, ledger = None, set(), {}
    if os.path.exists(budp):
        for l in open(budp):
            f = l.split()
            if f and f[0] == "main":
                budget = int(f[1])
            if f and f[0] == "lib":
                allowed |= set(f[1:])
            if f and f[0] == "sym":
                ledger[f[1]] = int(f[2])
    return budget, allowed, ledger


STACK_SIZES = ("STACK_WANT", "STACK_LEAST", "STACK_MARGIN")


def memory_map(vmh, a2m):
    """vm.h's stack sizes, and a2min's copies of them."""
    d = {}
    for l in open(vmh):
        m = re.match(r"#define\s+(STACK_WANT|STACK_LEAST|STACK_MARGIN)\s+0x([0-9A-Fa-f]+)U?\b", l)
        if m:
            d[m.group(1)] = int(m.group(2), 16)
    src = open(a2m).read()
    m = re.search(r"constexpr uint16_t VM_STACK_WANT = 0x([0-9A-Fa-f]+), VM_STACK_LEAST = 0x([0-9A-Fa-f]+), "
                  r"VM_STACK_MARGIN = 0x([0-9A-Fa-f]+);", src)
    return d, (tuple(int(m.group(i), 16) for i in (1, 2, 3)) if m else None)


def check(omfp, symp, budp, vmh=VMH, a2m=A2MIN, quiet=False):
    b0, main, lib, ledger, segs = measure(omfp, symp)
    budget, allowed, want = read_budget(budp)
    bad = []
    if budget is None:
        bad.append(f"no main line in {budp}; run with --update")
    elif b0 != budget:
        bad.append(f"the main segment is {b0} bytes, {budp} says {budget} ({b0 - budget:+d}); "
                   f"account for it in the commit and run with --update")
    for n in sorted(set(lib) - allowed):
        bad.append(f"new routine in the main segment: {n}, {lib[n]} bytes -- "
                   f"{HINT.get(n, 'the .sym says where it is')}")
    for n in sorted(set(ledger) - set(want)):
        bad.append(f"new in the main segment: {n}, {ledger[n]} bytes -- a global, or a function from a "
                   f"file with no `segment`; account for it and run with --update")
    for n in sorted(set(want) - set(ledger)):
        bad.append(f"gone from the main segment: {n} ({want[n]} bytes in {budp}); run with --update")
    for n in sorted(set(want) & set(ledger)):
        if want[n] != ledger[n]:
            bad.append(f"{n} is {ledger[n]} bytes in the main segment, {budp} says {want[n]} "
                       f"({ledger[n] - want[n]:+d})")
    d, a2 = memory_map(vmh, a2m)
    if len(d) != 3:
        bad.append(f"no STACK_WANT, STACK_LEAST and STACK_MARGIN in {vmh}")
    elif a2 is None:
        bad.append(f"no VM_STACK_WANT, VM_STACK_LEAST and VM_STACK_MARGIN in {a2m}")
    elif a2 != tuple(d[k] for k in STACK_SIZES):
        bad.append(f"a2min's stack sizes are " + ", ".join(f"${v:04X}" for v in a2) +
                   f"; {vmh} says " + ", ".join(f"${d[k]:04X}" for k in STACK_SIZES))
    for num, kind, length, name in segs[1:]:
        if kind & 0x1F != 0x00:
            bad.append(f"segment {num} '{name}' ({length} bytes) is kind ${kind:04X}, not code: the load "
                       f"file holds code and the main segment only, where the data bank reaches")
    if not quiet:
        print(f"bank-gate: {b0} bytes in the main segment (committed: {budget}), {len(segs) - 1} code "
              f"segments besides; {len(lib)} runtime routines, {sum(lib.values())} bytes; "
              f"{len(ledger)} other symbols, {sum(ledger.values())} bytes")
        for n, s in sorted(ledger.items(), key=lambda x: -x[1])[:6]:
            print(f"  {s:>6} {n}")
        for b in bad:
            print("  FAIL:", b)
    return bad


def update(omfp, symp, budp):
    b0, _, lib, ledger, _ = measure(omfp, symp)
    with open(budp, "w") as f:
        f.write("# The VM's main segment (scripts/bank-gate.py): its size, exactly, the\n"
                "# runtime routines allowed in it, and every other symbol in it with its\n"
                "# size. (Bank 0's until plan 2.) Rewritten by `just bank-gate --update`.\n")
        f.write(f"main {b0}\nlib {' '.join(sorted(lib))}\n")
        for n in sorted(ledger):
            f.write(f"sym {n} {ledger[n]}\n")
    print(f"bank-gate: {budp} now says {b0} bytes, {len(lib)} routines, {len(ledger)} other symbols")


def self_test(omfp, symp, budp):
    """D14: every rule must be able to fail. Plants on copies of the real
    outputs and sources, then one real one: a struct copy compiled by ORCA/C,
    which proves the table is read the way the linker writes it."""
    t = tempfile.mkdtemp()
    ok = True
    try:
        def expect(name, b, m, g, text, vmh=VMH, a2m=A2MIN):
            nonlocal ok
            bad = check(b, m, g, vmh, a2m, quiet=True)
            hit = any(text in x for x in bad)
            print(f"  {name:<46} {'refused' if hit else 'ACCEPTED -- the rule is decorative'}")
            ok &= hit

        def copy(src, name, old, new):
            p = os.path.join(t, name)
            s = open(src).read()
            assert s.count(old) == 1, f"PATTERN MISS in {src}: {old!r} -- update this self-test"
            open(p, "w").write(s.replace(old, new))     # not shutil.copy: a store file is read-only
            return p
        if check(omfp, symp, budp, quiet=True):
            print("  BASELINE FAILS -- fix the tree first"); return False
        g = os.path.join(t, "budget"); m = os.path.join(t, "sym")
        b0, main, lib, ledger, segs = measure(omfp, symp)
        syms = "".join(f"sym {n} {s}\n" for n, s in ledger.items())
        open(g, "w").write(f"main {b0 - 1}\nlib {' '.join(sorted(lib))}\n{syms}")
        expect("the main segment one byte larger than committed", omfp, symp, g, "the main segment is")
        open(g, "w").write(f"main {b0}\nlib {' '.join(sorted(set(lib) - {'memcpy'}))}\n{syms}")
        expect("a routine missing from the allowlist", omfp, symp, g, "new routine in the main segment: memcpy")
        open(g, "w").write(f"main {b0}\nlib {' '.join(sorted(lib))}\n" +
                           "".join(f"sym {n} {s - (n == 'vstack')}\n" for n, s in ledger.items()))
        expect("a global one byte larger than its entry", omfp, symp, g, "vstack is")
        with open(m, "w") as f:
            f.write(open(symp).read().replace("Global symbol table:\n",
                                              f"Global symbol table:\n\n{0x101:08X} G {main:02X} 00 planted\n", 1))
        expect("a symbol new to the main segment", omfp, m, budp, "new in the main segment: planted")
        margin = re.search(r"#define STACK_MARGIN +0x[0-9A-F]+U", open(VMH).read()).group(0)
        thin = copy(VMH, "margin.h", margin, re.sub(r"0x[0-9A-F]+U", "0x0100U", margin))
        expect("vm.h's margin not a2min's", omfp, symp, budp, "a2min's stack sizes", vmh=thin)
        a2l = re.search(r"VM_STACK_LEAST = 0x[0-9A-F]+,", open(A2MIN).read()).group(0)
        a2least = copy(A2MIN, "a2least.cpp", a2l, re.sub(r"0x[0-9A-F]+", "0x1000", a2l))
        expect("a2min's least not vm.h's", omfp, symp, budp, "a2min's stack sizes", a2m=a2least)
        # a data segment: the second segment's KIND (OMF v2, +$14) made $0001
        img = bytearray(open(omfp, "rb").read())
        off, n = 0, 0
        while True:
            bytecnt, = struct.unpack_from("<I", img, off)
            kind, = struct.unpack_from("<H", img, off + 0x14)
            if kind & 0x1F == 0x00:
                n += 1
                if n == 2:
                    break
            off += bytecnt
        struct.pack_into("<H", img, off + 0x14, (kind & ~0x1F) | 0x01)
        data = os.path.join(t, "data.omf")
        open(data, "wb").write(img)
        expect("a data segment besides the main one", data, symp, budp, "not code")
        # The real plant: a struct assignment in data.c links ~MOVE.
        src = os.path.join(t, "src")
        shutil.copytree("target/vm/c", src)
        with open(os.path.join(src, "data.c"), "a") as f:
            f.write("\nstruct gate_plant { uint8_t b[9]; };\n"
                    "void gate_plant(struct gate_plant *a, struct gate_plant *b) { *a = *b; }\n")
        srcs = [os.path.join(src, s) for s in open("target/vm/c/SOURCES").read().split("\n")
                if s and not s.startswith("#")]
        out = os.path.join(t, "cvm.omf")
        r = subprocess.run(["orcabuild", "-o", out, "-O", *srcs], capture_output=True, text=True)
        if r.returncode != 0:
            print("  the struct-copy plant DID NOT BUILD"); print(r.stdout[-800:], r.stderr[-800:]); return False
        expect("a struct copy (links ~MOVE)", out, os.path.join(t, "cvm.sym"), budp, "~MOVE")
    finally:
        shutil.rmtree(t)
    return ok


def main():
    a = sys.argv[1:]
    if a and a[0] == "--self-test":
        print("=== bank gate self-test (D14) ===")
        ok = self_test(*a[1:4])
        print("BANK GATE SELF-TEST OK" if ok else "BANK GATE SELF-TEST FAILED")
        return 0 if ok else 1
    omfp, symp, budp = a[:3]
    if "--update" in a:
        update(omfp, symp, budp)
        return 0
    return 1 if check(omfp, symp, budp) else 0


if __name__ == "__main__":
    sys.exit(main())
