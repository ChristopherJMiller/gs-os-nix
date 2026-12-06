#!/usr/bin/env python3
"""a2gs-repl: our REPL on the emulated IIgs, line by line -- the finish line
(docs/RUNNING.md, Route 3, "The REPL"; plan 2, Task 10).

A machine boots both of Task 9's disks -- .#a2gs-disk-repl, whose launcher
quits to /A2NIX/CVM on .#a2gs-disk-vm -- and the driver waits for the VM's
banner. For each line of the session it types the line and a Return, waits
for the whole line's echo and then for the next prompt, and compares the
rows between -- the answer, its rows joined: a long answer wraps at 80
columns -- with the line's answer in the .exp beside the session, the host's
(D7). Then Ctrl-D, and GS/OS's Program Launcher must take the display.

The card's work, line by line (docs/superpowers/plans/2026-12-05-card-on-
mame.md): after each answer `a2gs card` says how many accesses the VM made to
the card's registers and which verbs it wrote to CMD; the line's verbs must be
a2min's for the same line -- the same VM on the same line hands the card the
same jobs -- and the session must have had the card do each of REQUIRED. The
accesses are shown, not compared: the VM polls STATUS while the card works.
Then the same session on a machine with no card: each answer a2min's with no
card: the host's, except the lines the .heap beside the session lists --
lines that need the card's heap -- which must be E_NOMEM; slot 4's registers
never touched; and a last table of each line's time with the card and
without.

Beside each line: its emulated seconds on MAME, from the last key typed (the
Return: `a2gs type` says when) to the next prompt (`a2gs wait-text` says when
it matched; it looks every ~0.12 emulated s), and a2min's for the same
line -- `a2min --run-nix` on the line as a file, cycles at the IIgs's 2.8 MHz
-- and whether a2min's answer is MAME's. Both run the flake's cvm.omf, the
file on the volume. MAME's figure has a floor of ~1.2 emulated seconds: the
wait is a fresh `a2gs` process, ~0.1 s of wall time at MAME's ~12x, so a
line quicker than that reads as the floor (EMULATOR.md "Our REPL answers").

A line may press keys as it is typed: `<<Delete>>`, `<<Up>>`, any name
`a2gs key` knows. What the VM reads, and the host evaluates, is the line
with them applied as the VM's .CONSOLE does: Delete and Left (a Ctrl-H)
erase a character, Tab is a space, the rest are dropped.

  a2gs-repl.py --a2min A2MIN [--session tests/a2gs/repl.txt]
  a2gs-repl.py --update [--session tests/a2gs/repl.txt] [--nix nix-instantiate]
      the answers again, from the host: nix-instantiate --eval --strict -E on
      each line, /A2NIX/Data/ read as tests/a2gs/data/ (the volume's Data)

Exits 0 when every answer is the host's, 1 naming the first that is not (or
what failed), 77 (skipped) without Apple's ROM in the Nix store.
"""
import argparse
import os
import re
import subprocess
import sys
import tempfile
import types

SKIP = 77
PROMPT = "nix> "
COLS = 80
MHZ = 2.8e6                     # the IIgs's fast speed: a2min's cycles in seconds
DATA = ("/A2NIX/Data/", "tests/a2gs/data/")
BANNER = r"(?m)^a2nix REPL: ([0-9]+) bytes of C stack"
KEY = re.compile(r"<<([A-Za-z]+)>>")
# what the session's lines have the card do (measured on a2min, docs/superpowers/
# plans/2026-12-05-card-on-mame.md): the session fails if MAME's card never did one
REQUIRED = ("GEOMETRY", "HASH_INIT", "HASH_PUSH", "HASH_FINAL", "ALU64", "RESERVE", "LOOKUP")


def pieces(line):
    """the line as typed: (False, text) and (True, a key's name), in order"""
    out, i = [], 0
    for k in KEY.finditer(line):
        if k.start() > i:
            out.append((False, line[i:k.start()]))
        out.append((True, k.group(1)))
        i = k.end()
    if i < len(line):
        out.append((False, line[i:]))
    return out


def effective(line):
    """the line the VM reads: its keys applied as the VM's .CONSOLE does"""
    s = []
    for is_key, t in pieces(line):
        if not is_key:
            s.extend(t)
        elif t in ("Delete", "Left"):
            if s:
                s.pop()
        elif t == "Tab":
            s.append(" ")
    return "".join(s)


def nix_build(attr):
    p = subprocess.run(["nix", "build", f".#{attr}", "--no-link", "--print-out-paths"],
                       capture_output=True, text=True)
    return p.stdout.strip() if p.returncode == 0 else None


def read_session(path):
    lines = [l for l in open(path, encoding="ascii").read().split("\n") if l]
    exp = os.path.splitext(path)[0] + ".exp"
    return lines, exp


def read_heap(path):
    """the .heap beside the session: its lines that need the card's heap,
    E_NOMEM with no card (none if there is no .heap)"""
    heap = os.path.splitext(path)[0] + ".heap"
    if not os.path.exists(heap):
        return heap, set()
    return heap, {l for l in open(heap, encoding="ascii").read().split("\n") if l and not l.startswith("#")}


def update(args):
    lines, exp = read_session(args.session)
    out = []
    for ln in lines:
        p = subprocess.run([args.nix, "--eval", "--strict", "-E", effective(ln).replace(*DATA)],
                           capture_output=True, text=True)
        if p.returncode != 0:
            print(f"  {ln!r}: the host rejects it:\n{p.stderr.strip()}")
            return 1
        out.append(p.stdout.strip())
        print(f"  {ln[:60]:<60} {out[-1][:70]}")
    with open(exp, "w") as f:
        f.write("\n".join(out) + "\n")
    print(f"{exp}: {len(out)} answers, the host's -- read each against its line (D7)")
    return 0


def at(out):
    """the emulated time an a2gs command says it did its work at"""
    return float(re.search(r"at ([0-9.]+) s", out).group(1))


class Machine:
    """An a2gs session: each method one `a2gs` command"""

    def __init__(self, a2gs, name):
        self.a2gs, self.name = a2gs, name

    def run(self, *words, check=True):
        p = subprocess.run([self.a2gs, words[0], "--name", self.name, *words[1:]],
                           capture_output=True, text=True)
        if check and p.returncode != 0:
            raise RuntimeError(f"a2gs {' '.join(words)}: {(p.stdout + p.stderr).strip()}")
        return p.returncode, p.stdout

    def wait(self, regex, timeout):
        """the emulated time of the screen that matched"""
        return at(self.run("wait-text", regex, "--timeout", str(timeout))[1])

    def type(self, line):
        """the line, its keys pressed in turn, and Return: the emulated time
        the Return went in"""
        for is_key, t in pieces(line):
            if is_key:
                self.run("key", t)
            else:
                self.run("type", t.replace("\\", "\\\\"))
        return at(self.run("type", "\\r")[1])

    def rows(self):
        return self.run("text", "--raw")[1].rstrip("\n").split("\n")

    def card(self):
        """the program's accesses to the card's registers since the start, and
        the verbs it wrote to CMD: (accesses, {verb: count})"""
        text = self.run("card")[1].strip()
        c = re.fullmatch(r"card: (\d+) accesses; (.*)", text)
        if not c:
            raise RuntimeError(f"a2gs card: {text!r}")
        return int(c.group(1)), card_work(c.group(2))


def echo_rows(line):
    """the rows a typed line takes: the prompt and it, wrapped at 80"""
    full = PROMPT + line
    return [full[i:i + COLS] for i in range(0, len(full), COLS)]


def answer_of(rows, line):
    """the rows between the line's echo and the next prompt, joined"""
    want = [r.rstrip() for r in echo_rows(line)]
    seen = [r.rstrip() for r in rows]
    last = max(i for i, r in enumerate(seen) if r == PROMPT.rstrip())
    for start in range(last - len(want), -1, -1):
        if seen[start:start + len(want)] == want:
            return "".join(rows[start + len(want):last]).rstrip()
    raise RuntimeError(f"the echo of {line!r} is not on the screen:\n" + "\n".join(seen))


def card_work(text):
    """`GEOMETRY 1, ALU64 1` (or `none`) as {verb: count}, in its order"""
    if text.strip() == "none":
        return {}
    return {k: int(n) for k, n in (p.rsplit(" ", 1) for p in text.strip().split(", "))}


def show(work):
    return ", ".join(f"{k} {n}" for k, n in work.items()) or "none"


def a2min_line(a2min, vm, line, card=True):
    """a2min on the line, compiled on the target: its cycles, answer, card
    accesses and card work (the verbs written to CMD), with the card or none"""
    with tempfile.NamedTemporaryFile("w", suffix=".nix", delete=False) as f:
        f.write(line)
    try:
        env = dict(os.environ, A2MIN_PRINT="1", A2MIN_MOUNT=f"/A2NIX/Data={DATA[1].rstrip('/')}")
        if not card:
            env["A2MIN_NO_CARD"] = "1"
        p = subprocess.run([a2min, "--run-nix", vm, f.name], capture_output=True, text=True, env=env)
    finally:
        os.unlink(f.name)
    c = re.search(r"(\d+) instructions, (\d+) CPU cycles, (\d+) slot accesses", p.stdout)
    r = re.search(r"(?m)^result: (.*)$", p.stdout) or re.search(r"(?m)^(error: .*)$", p.stdout)
    v = re.search(r"(?m)^verbs: (.*)$", p.stdout)
    return types.SimpleNamespace(cycles=int(c.group(2)) if c else None,
                                 answer=r.group(1) if r else p.stdout.strip()[-80:],
                                 accesses=int(c.group(3)) if c else None,
                                 work=card_work(v.group(1)) if v else None)


def typed(args, m, vm, lines, answers, card, heap=frozenset(), heap_file=""):
    """Each line typed on the machine and checked. With the card: the answer
    the host's, and the card's work on the line -- the verbs the VM wrote to
    CMD, counted by the harness's taps -- a2min's for the same line; the
    session must have exercised REQUIRED. With none: the answer a2min's with
    no card -- the host's, or E_NOMEM for a line in heap (it needs the
    card's heap), and only for those -- and slot 4's registers never
    touched. Then Ctrl-D, and GS/OS's Program
    Launcher must take the display. Returns (what was wrong or None, each
    line's (MAME seconds, a2min's line))."""
    bad, out, seen = None, [], {}
    t = m.wait(BANNER, 180)
    stack = re.search(BANNER, "\n".join(r.rstrip() for r in m.rows())).group(1)
    print(f"{'with the card' if card else 'with no card'}: the banner at {t:.1f} emulated seconds, "
          f"{stack} bytes of C stack")
    print(f"{'line':<44} {'MAME s':>7} {'a2min s':>8} {'a2min cycles':>13} {'ratio':>6}  answer")
    acc0, work0 = m.card()
    for i, (ln, want) in enumerate(zip(lines, answers), 1):
        # the line's echo makes the last row more than the prompt at once;
        # answer_of finds the echo, or says it is not there
        t0 = m.type(ln)
        t1 = m.wait(r"(?m)^nix>\n*\Z", 600)
        got = answer_of(m.rows(), effective(ln))
        acc1, work1 = m.card()          # after the answer: the line's time is t1 - t0, unchanged
        work = {k: n - work0.get(k, 0) for k, n in work1.items() if n != work0.get(k, 0)}
        accesses, acc0, work0 = acc1 - acc0, acc1, work1
        for k, n in work.items():
            seen[k] = seen.get(k, 0) + n
        mine = a2min_line(args.a2min, vm, effective(ln), card)
        secs = mine.cycles / MHZ if mine.cycles else float("nan")
        out.append((t1 - t0, mine))
        if card:
            right = got == want
            same = "ok" if right else f"DIFFERS: {got[:40]!r}"
            if mine.answer != got:
                same += f", a2min's {mine.answer[:40]!r}"
        else:
            wanted = "error: E_NOMEM" if ln in heap else want
            right = got == mine.answer == wanted
            same = ("ok" if got == want else got) if right else f"DIFFERS: {got[:40]!r}, a2min's {mine.answer[:40]!r}"
        print(f"{ln[:44]:<44} {t1 - t0:>7.2f} {secs:>8.2f} {mine.cycles or 0:>13,} {(t1 - t0) / secs:>6.2f}  {same}")
        print(f"{'':4}card: {accesses:,} accesses (a2min {mine.accesses or 0:,}); "
              + (show(mine.work) if work == mine.work else f"MAME {show(work)}, a2min {show(mine.work or {})}"))
        if not right and bad is None:
            if card:
                bad = f"line {i}, {ln!r}: MAME's answer is {got!r}, the host's {want!r}"
            elif ln in heap:
                bad = (f"line {i}, {ln!r}: with no card MAME answers {got!r}, a2min {mine.answer!r}; "
                       f"{heap_file} lists it as needing the card's heap: E_NOMEM")
            else:
                bad = (f"line {i}, {ln!r}: with no card MAME answers {got!r}, a2min {mine.answer!r}; "
                       f"the host's {want!r} (only a line {heap_file} lists may be E_NOMEM)")
        if card and work != mine.work and bad is None:
            bad = f"line {i}, {ln!r}: MAME's card work {show(work)}, a2min's {show(mine.work or {})}"
    if card:
        missing = [v for v in REQUIRED if v not in seen]
        if missing and bad is None:
            bad = f"the session never had the card do {', '.join(missing)}: {show(seen)}"
    elif acc0 and bad is None:
        bad = f"with no card, the VM touched slot 4's registers: {acc0} accesses, {show(work0)}"
    m.run("key", "Ctrl+D")
    # the VM quits, and GS/OS's Program Launcher takes the display in super
    # hi-res, where a hang, the monitor or GS/OS's system death stay in text
    rc, text = m.run("wait-mode", "shr", "--timeout", "30", check=False)
    if rc != 0:
        bad = bad or f"after Ctrl-D, no Program Launcher: {text.strip()[:300]}"
    return bad, out


def booted(a2gs, name, disks, card):
    m = Machine(a2gs, name)
    m.run("start", *(w for d in disks for w in ("--disk", d)), *(() if card else ("--no-card",)))
    return m


def check(args):
    lines, exp = read_session(args.session)
    answers = [l for l in open(exp).read().split("\n") if l]
    if len(answers) != len(lines):
        print(f"{exp}: {len(answers)} answers for {len(lines)} lines; run with --update")
        return 1
    if nix_build("apple2gs-roms") is None:
        print("A2GS-REPL SKIP: the apple2gs ROM is not in the Nix store (nix/pkgs/apple2gs-roms.nix)")
        return SKIP
    a2gs, boot, vol, cvm = (nix_build(a) for a in ("a2gs", "a2gs-disk-repl", "a2gs-disk-vm", "cvm"))
    if None in (a2gs, boot, vol, cvm):
        print("A2GS-REPL FAILED: cannot build .#a2gs, .#a2gs-disk-repl, .#a2gs-disk-vm and .#cvm")
        return 1
    vm = f"{cvm}/cvm.omf"
    heap_file, heap = read_heap(args.session)
    stale = sorted(heap - set(lines))
    if stale:
        print(f"A2GS-REPL FAILED: {heap_file} lists lines the session does not have: {stale[0]!r}")
        return 1
    disks = (f"{boot}/boot.po", f"{vol}/volume.po")
    runs = {}
    bad = None
    for card in (True, False):
        m = booted(f"{a2gs}/bin/a2gs", f"a2gs-repl-{'' if card else 'nocard-'}{os.getpid()}", disks, card)
        try:
            bad, runs[card] = typed(args, m, vm, lines, answers, card, heap, heap_file)
        except RuntimeError as e:
            bad = str(e)
        finally:
            m.run("stop", check=False)
        if bad:
            print(f"  {bad}\nA2GS-REPL FAILED")
            return 1
    print(f"{'what the card buys':<44} {'MAME s':>7} {'no card':>8} {'a2min cycles':>13} {'no card':>13}")
    nomem = 0
    for ln, (s1, c1), (s0, c0) in zip(lines, runs[True], runs[False]):
        nomem += c0.answer == "error: E_NOMEM"
        what = "E_NOMEM" if c0.answer == "error: E_NOMEM" else f"{c0.cycles or 0:,}"
        print(f"{ln[:44]:<44} {s1:>7.2f} {s0:>8.2f} {c1.cycles or 0:>13,} {what:>13}")
    print(f"A2GS-REPL OK: {len(lines)} lines typed on the emulated IIgs, every answer the host's, "
          f"the card's work a2min's line by line; with no card {len(lines) - nomem} lines the host's, "
          f"{nomem} E_NOMEM (the card's heap)")
    return 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--a2min")
    ap.add_argument("--session", default="tests/a2gs/repl.txt")
    ap.add_argument("--update", action="store_true")
    ap.add_argument("--nix", default="nix-instantiate")
    args = ap.parse_args()
    if args.update:
        return update(args)
    if not args.a2min:
        ap.error("--a2min is needed to check")
    return check(args)


if __name__ == "__main__":
    sys.exit(main())
