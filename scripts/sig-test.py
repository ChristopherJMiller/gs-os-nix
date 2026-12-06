#!/usr/bin/env python3
"""sig-test: Ed25519 vectors through the VM (docs/ED25519.md).

Each FILE.vec is one run of `a2min --sig`: the VM reads its lines, one after
another -- ok and fail interleaved, so no state may pass from one check to
the next (Review Focus 4) -- checks each with ed25519_verify and prints
`<label> ok` or `<label> fail <reason>`. That output, less the `in` lines
A2MIN_SIG_TRACE=1 adds, must be FILE.exp line for line. The environment
passes through to a2min (`just sig A2MIN_NO_CARD=1`).

Prints, for each file, how many lines match, by the reason its .exp gives;
then SIG OK, or the first line that differs and SIG FAILED.

  sig-test.py --a2min A2MIN --vm CVM.OMF FILE.vec...
"""
import argparse
import os
import subprocess
import sys
import time

REASONS = ["ok", "s-noncanonical", "r-small-order", "a-noncanonical", "a-small-order",
           "a-invalid", "mismatch"]


def reason(line):
    w = line.split()
    return w[1] if len(w) == 2 else w[2] if len(w) == 3 and w[1] == "fail" else "?"


def run(a2min, vm, vec):
    exp_path = vec[:-4] + ".exp"
    with open(exp_path) as f:
        want = f.read().splitlines()
    t0 = time.time()
    p = subprocess.run([a2min, "--sig", vm, vec], capture_output=True, text=True, env=os.environ)
    secs = time.time() - t0
    got = [ln for ln in p.stdout.splitlines() if not ln.startswith("in ")]
    total, match = {}, {}
    first = None
    for i in range(max(len(want), len(got))):
        w = want[i] if i < len(want) else None
        g = got[i] if i < len(got) else None
        if w is not None:
            r = reason(w)
            total[r] = total.get(r, 0) + 1
            if w == g:
                match[r] = match.get(r, 0) + 1
        if w != g and first is None:
            first = (i + 1, w, g)
    n = sum(match.values())
    by = ", ".join(f"{r} {match.get(r, 0)}/{total[r]}" for r in REASONS + sorted(set(total) - set(REASONS))
                   if r in total)
    print(f"{os.path.basename(vec)}: {n} of {len(want)} lines match ({by}); {secs:.0f} s")
    for ln in p.stderr.splitlines():
        if ln.startswith("a2min --sig"):
            print("  " + ln)
    if first is None and p.returncode != 0:
        first = (len(want) + 1, "(a2min exit 0)", f"exit {p.returncode}: {p.stderr.strip()[-300:]}")
    if first is not None:
        line, w, g = first
        print(f"  line {line}: want {w!r}")
        print(f"  line {line}:  got {g!r}")
        if p.returncode != 0 and p.stderr:
            print("  a2min: " + p.stderr.strip().splitlines()[-1])
        return False
    return True


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--a2min", required=True)
    ap.add_argument("--vm", required=True)
    ap.add_argument("vec", nargs="+")
    a = ap.parse_args()
    ok = True
    for vec in a.vec:
        if not vec.endswith(".vec"):
            sys.exit(f"{vec}: not a .vec file")
        ok = run(a.a2min, a.vm, vec) and ok
    print("SIG OK" if ok else "SIG FAILED")
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
