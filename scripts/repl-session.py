#!/usr/bin/env python3
"""repl-session: M3 (docs/COMPILER.md "Stage 4"), a session of typed lines.

tests/repl/NAME.txt is what is typed: a line ends at a CR (the IIgs's
Return key) or an LF, as repl.c reads it. tests/repl/NAME.exp holds an
answer for each line that is not empty, in order: the host's (`nix-instantiate
--eval --strict -E`), or -- for a line Nix rejects too -- the VM's error line,
as an eval-fail fixture's is (D7). `a2min --repl` must write exactly the
transcript they make: a prompt before each line read, and each answer on a
line of its own. Two sessions: `session`, whose heavy lines fill mature
space across lines -- a later line's collection takes an earlier line's
garbage -- and `light`, the same less those, for GC stress, under which the
heavy lines are beyond the VM (E_NOMEM, alone as in a session).

--console runs a session as a IIgs with no shell does: `A2MIN_NO_STD=1`, so
GetStdRefNum gives no standard input or output and the VM opens `.CONSOLE`
(plan 2, Task 8). There nobody else echoes: the transcript is the banner,
`a2nix REPL: N bytes of C stack`, then per line the prompt, the VM's echo of
each key (Delete or Ctrl-H as BS SP BS, a Return as a CR) and the answer,
ending in a CR; Ctrl-D on an empty line ends the session. The `console`
session is typed as on a IIgs keyboard: Returns, a Delete, a line longer
than the screen, Ctrl-D. a2min must also see the display turned to text.

  repl-session.py --a2min A2MIN --vm CVM.OMF [--session NAME] [--gc-stress] [--console]
  repl-session.py --update --a2min A2MIN --vm CVM.OMF [--nix nix-instantiate] [--console]
      the answers again: the host's, and for a line it rejects the VM's error
      line (printed, to be read)
  repl-session.py --self-test --a2min A2MIN
      VMs built with a REPL bug planted must each fail the session (D14)
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile

PROMPT = b"nix> "
BANNER = re.compile(rb"a2nix REPL: (\d+) bytes of C stack\r")
DISPLAY = "the display: text"
SESSION = ANSWERS = None
# The mature collections a session must make across its lines, counted by
# a2min over the whole session ("the session: N of mature space"): `session`'s
# heavy lines promote ~2.5 MB, five 512 KB halves' worth (9 as measured).
MIN_MATURE = {"session": 5}


def use(name):
    global SESSION, ANSWERS
    SESSION, ANSWERS = f"tests/repl/{name}.txt", f"tests/repl/{name}.exp"


def lines_of(data):
    """repl.c's reading: the lines, empty ones included, and whether the
    input ended with a terminator (then a last prompt reads its end)"""
    out, cur, ended = [], bytearray(), True
    for b in data:
        if b in (0x0D, 0x0A):
            out.append(bytes(cur))
            cur = bytearray()
            ended = True
        else:
            cur.append(b)
            ended = False
    if cur:
        out.append(bytes(cur))
    return out, ended


def transcript(data, answers):
    lines, ended = lines_of(data)
    t, k = bytearray(), 0
    for ln in lines:
        t += PROMPT
        if ln:
            t += answers[k] + b"\n"
            k += 1
    if ended:
        t += PROMPT
    return bytes(t)


def console_lines(data):
    """What the VM makes of keys on .CONSOLE: the lines, Delete and Ctrl-H
    applied, Return (CR) ending each, Tab a space and every other control key
    dropped -- the arrows, Esc, Ctrl-L are the console driver's commands, not
    the line's; whether Ctrl-D ended them; the transcript's echo for each"""
    out, echo, cur, e = [], [], bytearray(), bytearray()
    for b in data:
        if b == 0x04:
            if not cur:
                return out, echo, True
            continue
        if b in (0x7F, 0x08):
            if cur:
                cur.pop()
                e += b"\x08 \x08"
            continue
        if b == 0x0D:
            out.append(bytes(cur))
            echo.append(bytes(e) + b"\r")
            cur, e = bytearray(), bytearray()
            continue
        if b == 0x09:
            b = 0x20
        elif b < 0x20:
            continue
        cur.append(b)
        e.append(b)
    return out, echo, False


def console_transcript(data, answers):
    lines, echo, ctrl_d = console_lines(data)
    t, k = bytearray(), 0
    for ln, ec in zip(lines, echo):
        t += PROMPT + ec
        if ln:
            t += answers[k] + b"\r"
            k += 1
    t += PROMPT
    if ctrl_d:
        t += b"\r"
    return bytes(t)


def run_vm(a2min, vm, gc_stress, console=False):
    # On 512 KB halves, the size the sessions were written against: on a2min's
    # 8 MB ones `session`'s heavy lines never fill one (HEAP.md "Long lists").
    env = dict(os.environ, A2MIN_CARD_HALF="0x80000")
    if console:
        env["A2MIN_NO_STD"] = "1"
    p = subprocess.run([a2min, "--repl-gc-stress" if gc_stress else "--repl", vm, SESSION],
                       capture_output=True, timeout=3600, env=env)
    return p.stdout, p.stderr.decode(errors="replace")


def answers():
    with open(ANSWERS, "rb") as f:
        return [l for l in f.read().split(b"\n") if l]


def check(args, vm=None, quiet=False):
    data = open(SESSION, "rb").read()
    got, err = run_vm(args.a2min, vm or args.vm, args.gc_stress, args.console)
    if args.console:
        want = console_transcript(data, answers())
        b = BANNER.match(got)
        if not b or DISPLAY not in err:
            if not quiet:
                print(f"  the VM wrote {got[:80]!r}: " +
                      ("no banner" if not b else f"and a2min did not see {DISPLAY!r} ({err.strip()[-200:]})") +
                      "\nREPL SESSION FAILED")
            return False
        got = got[b.end():]
    else:
        want = transcript(data, answers())
    m = re.search(r"the session: (\d+) of mature space", err)
    mature, need = int(m.group(1)) if m else -1, 0 if args.gc_stress else MIN_MATURE.get(args.session, 0)
    if got == want and mature < need:
        if not quiet:
            print(f"  the session collected mature space {mature if m else 'no'} times, under {need}: "
                  f"its heavy lines no longer fill a half\nREPL SESSION FAILED")
        return False
    if got == want:
        if not quiet:
            n = sum(1 for l in (console_lines(data) if args.console else lines_of(data))[0] if l)
            print(f"REPL SESSION OK ({args.session}{', GC stress' if args.gc_stress else ''}"
                  f"{', on .CONSOLE: ' + b.group(1).decode() + ' bytes of C stack' if args.console else ''}): "
                  f"{n} lines typed, every answer as the host's"
                  f"; {err.strip()}")
        return True
    if not quiet:
        nl = b"\r" if args.console else b"\n"
        g, w = got.split(nl), want.split(nl)
        for i, (a, b) in enumerate(zip(g, w)):
            if a != b:
                print(f"  line {i + 1}: the VM wrote {a[:200]!r}\n           the session wants {b[:200]!r}")
                break
        else:
            print(f"  the VM wrote {len(g)} lines, the session wants {len(w)}")
        print("REPL SESSION FAILED")
    return False


def update(args):
    data = open(SESSION, "rb").read()
    typed = [l for l in (console_lines(data) if args.console else lines_of(data))[0] if l]
    got, _ = run_vm(args.a2min, args.vm, False, args.console)
    if args.console:                            # the echo and the answer share the CRs: the answers alone
        b = BANNER.match(got)
        got = got[b.end():] if b else got
        echo = set(console_lines(data)[1])
        vm = [l for l in got.replace(PROMPT, b"").split(b"\r") if l and l + b"\r" not in echo]
    else:
        vm = [l[len(PROMPT):] if l.startswith(PROMPT) else l for l in got.split(b"\n")]
        vm = [l for l in (l.replace(PROMPT, b"") for l in vm) if l]
    out, ok = [], True
    for i, ln in enumerate(typed):
        p = subprocess.run([args.nix, "--eval", "--strict", "-E", ln.decode()], capture_output=True)
        if p.returncode == 0:
            out.append(p.stdout.strip())
        else:
            mine = vm[i] if i < len(vm) else b""
            if not mine.startswith(b"error: "):
                print(f"  {ln!r}: the host rejects it, the VM answers {mine!r}")
                ok = False
            print(f"  {ln.decode()[:60]:<60} host rejects it; the VM's {mine.decode()}")
            out.append(mine)
    with open(ANSWERS, "wb") as f:
        f.write(b"\n".join(out) + b"\n")
    print(f"{ANSWERS}: {len(out)} answers" + ("" if ok else " -- SOME NEED READING"))
    return 0 if ok else 1


def self_test(args):
    """Each plant is a way M3's loop goes wrong that its own lines would hide"""
    plants = [
        ("a CR does not end a line", "if (c == '\\r' || c == '\\n') break;", "if (c == '\\n') break;"),
        ("an empty line is compiled", "        if (n == 0) continue;", "        if (0) continue;"),
        ("the prompt is not written", "        rw(0x2013, out, (void *)PROMPT", "        if (0) rw(0x2013, out, (void *)PROMPT"),
        ("a line is read after the last one", "        n = 0;\n        for (;;) {", "        for (;;) {"),
        # .CONSOLE's (the console session): each is the IIgs's own failure
        ("console: no echo", "(void *)&c, 1, &got);   /* the echo */", "(void *)&c, 0, &got);   /* the echo */"),
        ("console: Delete erases nothing", "if (n) { --n; rw(0x2013, out", "if (n) { rw(0x2013, out"),
        ("console: Ctrl-D does not end it", "if (c == 0x04) {", "if (c == 0x14) {"),
        ("console: control keys reach the driver", "if (c != 0x09) continue;", "if (c != 0x09) {}"),
        ("console: the display left as it was", "        sta >0xE0C029\n", "        nop\n"),
    ]
    ok = True
    work = tempfile.mkdtemp()
    try:
        for name, old, new in plants:
            src = os.path.join(work, "src")
            shutil.rmtree(src, ignore_errors=True)
            shutil.copytree("target/vm/c", src)
            p = os.path.join(src, "memory.c" if "display" in name else "repl.c")
            s = open(p).read()
            if s.count(old) != 1:
                print(f"  {name:<40} PATTERN MISS -- update this self-test"); ok = False; continue
            open(p, "w").write(s.replace(old, new))
            srcs = [os.path.join(src, l.strip()) for l in open("target/vm/c/SOURCES") if l.strip() and not l.startswith("#")]
            vm = os.path.join(work, "cvm.omf")
            r = subprocess.run(["orcabuild", "-o", vm, "-O", *srcs], capture_output=True, text=True)
            if r.returncode != 0:
                print(f"  {name:<40} DID NOT BUILD"); ok = False; continue
            console = name.startswith("console")
            use("console" if console else args.session)
            caught = not check(argparse.Namespace(**{**vars(args), "gc_stress": False, "console": console}),
                               vm=vm, quiet=True)
            use(args.session)
            print(f"  {name:<40} {'caught' if caught else 'SURVIVED -- the session is decorative'}")
            ok &= caught
    finally:
        shutil.rmtree(work)
    print("REPL SESSION SELF-TEST OK" if ok else "REPL SESSION SELF-TEST FAILED")
    return ok


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--a2min", required=True)
    ap.add_argument("--vm")
    ap.add_argument("--gc-stress", action="store_true")
    ap.add_argument("--console", action="store_true")
    ap.add_argument("--session", default="session")
    ap.add_argument("--update", action="store_true")
    ap.add_argument("--nix", default="nix-instantiate")
    ap.add_argument("--self-test", action="store_true")
    args = ap.parse_args()
    use(args.session)
    if args.self_test:
        return 0 if self_test(args) else 1
    if args.update:
        return update(args)
    return 0 if check(args) else 1


if __name__ == "__main__":
    sys.exit(main())
