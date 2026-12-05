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

SKIP = 77
PROMPT = "nix> "
COLS = 80
MHZ = 2.8e6                     # the IIgs's fast speed: a2min's cycles in seconds
DATA = ("/A2NIX/Data/", "tests/a2gs/data/")
BANNER = r"(?m)^a2nix REPL: ([0-9]+) bytes of C stack"
KEY = re.compile(r"<<([A-Za-z]+)>>")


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


def a2min_line(a2min, vm, line):
    """a2min's cycles and answer for the line, compiled on the target"""
    with tempfile.NamedTemporaryFile("w", suffix=".nix", delete=False) as f:
        f.write(line)
    try:
        env = dict(os.environ, A2MIN_PRINT="1", A2MIN_MOUNT=f"/A2NIX/Data={DATA[1].rstrip('/')}")
        p = subprocess.run([a2min, "--run-nix", vm, f.name], capture_output=True, text=True, env=env)
    finally:
        os.unlink(f.name)
    c = re.search(r"(\d+) instructions, (\d+) CPU cycles", p.stdout)
    r = re.search(r"(?m)^result: (.*)$", p.stdout) or re.search(r"(?m)^(error: .*)$", p.stdout)
    return (int(c.group(2)) if c else None), (r.group(1) if r else p.stdout.strip()[-80:])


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
    m = Machine(f"{a2gs}/bin/a2gs", f"a2gs-repl-{os.getpid()}")
    m.run("start", "--disk", f"{boot}/boot.po", "--disk", f"{vol}/volume.po")
    bad = None
    try:
        t = m.wait(BANNER, 180)
        stack = re.search(BANNER, "\n".join(r.rstrip() for r in m.rows())).group(1)
        print(f"the banner at {t:.1f} emulated seconds: {stack} bytes of C stack")
        print(f"{'line':<44} {'MAME s':>7} {'a2min s':>8} {'a2min cycles':>13} {'ratio':>6}  answer")
        for i, (ln, want) in enumerate(zip(lines, answers), 1):
            # the line's echo makes the last row more than the prompt at once;
            # answer_of finds the echo, or says it is not there
            t0 = m.type(ln)
            t1 = m.wait(r"(?m)^nix>\n*\Z", 600)
            got = answer_of(m.rows(), effective(ln))
            cycles, mine = a2min_line(args.a2min, vm, effective(ln))
            secs = cycles / MHZ if cycles else float("nan")
            same = "ok" if got == want else f"DIFFERS: {got[:40]!r}"
            if mine != got:
                same += f", a2min's {mine[:40]!r}"
            print(f"{ln[:44]:<44} {t1 - t0:>7.2f} {secs:>8.2f} {cycles or 0:>13,} {(t1 - t0) / secs:>6.2f}  {same}")
            if got != want and bad is None:
                bad = f"line {i}, {ln!r}: MAME's answer is {got!r}, the host's {want!r}"
        m.run("key", "Ctrl+D")
        # the VM quits, and GS/OS's Program Launcher takes the display in super
        # hi-res, where a hang, the monitor or GS/OS's system death stay in text
        rc, out = m.run("wait-mode", "shr", "--timeout", "30", check=False)
        if rc != 0:
            bad = bad or f"after Ctrl-D, no Program Launcher: {out.strip()[:300]}"
    except RuntimeError as e:
        bad = str(e)
    finally:
        m.run("stop", check=False)
    if bad:
        print(f"  {bad}\nA2GS-REPL FAILED")
        return 1
    print(f"A2GS-REPL OK: {len(lines)} lines typed on the emulated IIgs, every answer the host's")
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
