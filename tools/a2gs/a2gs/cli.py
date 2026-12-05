"""a2gs's commands (docs/RUNNING.md, Route 3).

Every command but `start` talks to a session, by default the latest one
started. A command that cannot do what it was asked exits non-zero and says
what it saw: the machine's state, the emulated time, MAME's log.
"""
from __future__ import annotations

import argparse
import contextlib
import io
import json
import os
import re
import shutil
import sys
import time
from pathlib import Path

from . import session as sess
from .keys import UnknownKey, parse_chord
from .mouse import CAL_B, CAL_C, DEFAULT_SCALE, HOME, MOUSE_HOLD, plan_moves, plan_steps, scale_from, to_counts
from .proto import MachineDead, Session, WallTimeout, log_tail
from .screen import decode_text, mode_of
from .script import run_script


class Fail(Exception):
    """A command failed: the message says what was seen."""


def _session(args) -> Session:
    name = args.name or sess.latest()
    s = Session(sess.session_dir(name))
    if not (s.dir / "machine.json").exists():
        raise Fail(f"no session {name} under {sess.root()}")
    return s


def _ok(rsp, what: str):
    if not rsp.ok:
        raise Fail(f"{what}: {rsp.message} (at {rsp.time:.2f} s)")
    return rsp


def _addr(text: str) -> int:
    a = int(text, 0)
    if not 0 <= a <= 0xFFFFFF:
        raise Fail(f"address {text} is not 24 bits")
    return a


def _boot_card_slot(disk: Path) -> int | None:
    meta = disk.parent / "boot.json"
    if meta.exists():
        return json.loads(meta.read_text()).get("card_slot")
    return None


def cmd_start(args) -> int:
    disks = [Path(d) for d in (args.disk or [os.environ["A2GS_DISK"]])]
    disk_slot = _boot_card_slot(disks[0])
    if args.no_card:
        slot = None
    elif args.card_slot is None:
        slot = disk_slot if disk_slot is not None else 4
    else:
        slot = args.card_slot
        if disk_slot is not None and slot != disk_slot:
            raise Fail(f"--card-slot {slot}, but the boot disk's CARD.SLOT says {disk_slot}")
    s = sess.start(args.name or "gs", ram=args.ram, card_slot=slot, disks=disks,
                   window=args.window, keep=args.keep)
    print(f"started {s.dir.name}: pid {s.pid()}, {s.dir}")
    return 0


def cmd_stop(args) -> int:
    name = _session(args).dir.name                  # a typo is refused, not "stopped"
    sess.stop(name)
    print(f"stopped {name}")
    return 0


def cmd_status(args) -> int:
    print(json.dumps(sess.status(args.name or sess.latest()), indent=1))
    return 0


def cmd_peek(args) -> int:
    n = int(args.len, 0)
    rsp = _ok(_session(args).call("peek", f"{_addr(args.addr):X}", str(n)), "peek")
    print(rsp.payload.decode())
    return 0


def cmd_poke(args) -> int:
    bytes.fromhex(args.hex)                         # refuse bad hex here, not in Lua
    _ok(_session(args).call("poke", f"{_addr(args.addr):X}", args.hex.upper()), "poke")
    return 0


def cmd_sleep(args) -> int:
    """Run the machine for SECONDS of emulated time."""
    s = _session(args)
    t0 = _ok(s.call("time"), "time").time
    want = float(args.seconds)
    deadline = time.monotonic() + 30 + 2 * want
    while _ok(s.call("time"), "time").time - t0 < want:
        if time.monotonic() > deadline:
            raise Fail(f"emulated time stalled: {want} s asked for, wall-clock cap passed")
        time.sleep(0.05)
    return 0


def shot(s: Session, out: Path, raw: bool) -> Path:
    snapdir = s.dir / "snap"
    before = {p: p.stat().st_mtime_ns for p in snapdir.rglob("*.png")}
    _ok(s.call("snap"), "snap")
    deadline = time.monotonic() + 10
    new = []
    while not new:
        new = [p for p in snapdir.rglob("*.png") if before.get(p) != p.stat().st_mtime_ns]
        if not new and time.monotonic() > deadline:
            raise Fail("MAME wrote no snapshot")
        time.sleep(0.02)
    src = max(new, key=lambda p: p.stat().st_mtime_ns)
    out.parent.mkdir(parents=True, exist_ok=True)
    if raw:
        shutil.copyfile(src, out)
    else:
        from PIL import Image                       # the 2x vertical: MAME's IIgs snapshot is 704 x 231
        with Image.open(src) as im:
            im.resize((im.width, im.height * 2), Image.NEAREST).save(out)
    return out


def cmd_shot(args) -> int:
    print(shot(_session(args), Path(args.file), args.raw))
    return 0


def cmd_log(args) -> int:
    print(log_tail(_session(args).dir, args.n))
    return 0


ESCAPES = {"r": "\r", "n": "\r", "t": "\t", "e": "\x1b", "\\": "\\"}


def unescape(text: str) -> str:
    """`type`'s escapes: \\r and \\n are Return, \\t Tab, \\e Esc, \\\\ a backslash."""
    out, i = [], 0
    while i < len(text):
        c = text[i]
        if c == "\\" and i + 1 < len(text) and text[i + 1] in ESCAPES:
            out.append(ESCAPES[text[i + 1]])
            i += 2
        else:
            out.append(c)
            i += 1
    return "".join(out)


def cmd_type(args) -> int:
    r = _ok(_session(args).call("post", unescape(args.text), timeout_wall=30 + len(args.text)), "type")
    print(f"at {r.time:.3f} s")             # answered once all is typed: when the last key went in
    return 0


KEY_FRAMES = 6          # a key held 0.1 s: the ADB keyboard is scanned every frame


def cmd_key(args) -> int:
    s = _session(args)
    for chord in args.chords:
        try:
            fields = parse_chord(chord)
        except UnknownKey as e:
            raise Fail(str(e))
        _ok(s.call("press", str(KEY_FRAMES), *fields), f"key {chord}")
    return 0


def screen_of(s: Session) -> tuple[str, list[str], float]:
    """The machine's video mode, its text page decoded, and the emulated time."""
    rsp = _ok(s.call("screen"), "screen")
    raw = rsp.payload
    main, aux, sw = raw[:1024], raw[1024:2048], raw[2048:2053]
    rows = decode_text(main, aux, col80=bool(sw[1] & 0x80), altchar=bool(sw[2] & 0x80))
    return mode_of(sw), rows, rsp.time


def cmd_text(args) -> int:
    mode, rows, t = screen_of(_session(args))
    if mode not in ("text40", "text80") and not args.raw:
        raise Fail(f"not a text mode: {mode} (at {t:.2f} s); --raw reads the text page anyway")
    print("\n".join(rows if args.raw else [r.rstrip() for r in rows]))
    return 0


def cmd_wait_text(args) -> int:
    s = _session(args)
    pattern = re.compile(args.regex)
    timeout = float(args.timeout)
    cap = float(args.wall_cap) if args.wall_cap is not None else 30 + 2 * timeout
    t0 = _ok(s.call("time"), "time").time
    w0 = time.monotonic()
    while True:
        mode, rows, t = screen_of(s)
        # the screen as `a2gs text` prints it, each row without its trailing
        # blanks: `$` ends what is seen
        screen = "\n".join(r.rstrip() for r in rows)
        if mode in ("text40", "text80") and pattern.search(screen):
            print(f"at {t:.3f} s")          # the emulated time of the screen that matched
            return 0
        if t - t0 > timeout or time.monotonic() - w0 > cap:
            why = (f"{timeout:g} emulated seconds passed" if t - t0 > timeout
                   else f"the wall-clock cap of {cap:g} s passed at {t - t0:.1f} emulated seconds")
            raise Fail(f"no {args.regex!r} on the screen: {why} (at {t:.2f} s, mode {mode})\n{screen}")
        time.sleep(0.01)                    # ~0.12 emulated s at MAME's ~12x, headless


def cmd_wait_mode(args) -> int:
    """Wait until the display is in MODE (text40, text80, shr, graphics): after
    the VM quits, GS/OS's Program Launcher takes it in super hi-res, where a
    hang, the monitor and GS/OS's system death stay in text."""
    s = _session(args)
    timeout = float(args.timeout)
    cap = float(args.wall_cap) if args.wall_cap is not None else 30 + 2 * timeout
    t0 = _ok(s.call("time"), "time").time
    w0 = time.monotonic()
    while True:
        mode, rows, t = screen_of(s)
        if mode == args.mode:
            print(f"at {t:.3f} s")
            return 0
        if t - t0 > timeout or time.monotonic() - w0 > cap:
            why = (f"{timeout:g} emulated seconds passed" if t - t0 > timeout
                   else f"the wall-clock cap of {cap:g} s passed at {t - t0:.1f} emulated seconds")
            screen = "\n".join(r.rstrip() for r in rows)
            raise Fail(f"not {args.mode}: {why} (at {t:.2f} s, mode {mode})\n{screen}")
        time.sleep(0.01)


def in_process(name: str):
    """A script's runner: each line an a2gs command on session `name`."""
    def run(words: list[str]) -> tuple[int, str]:
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            try:
                # --name right after the verb: the line's own words may end with `-- -1`
                rc = main(words[:1] + ["--name", name] + words[1:])
            except SystemExit as e:                 # argparse refusing the line
                rc = e.code if isinstance(e.code, int) else 2
        return rc, (out.getvalue() + err.getvalue()).strip()
    return run


def cmd_run(args) -> int:
    name = args.name or sess.latest()
    out = Path(args.out or f"target/build/a2gs-run/{Path(args.script).stem}")
    rc = run_script(in_process(name), Path(args.script), out)
    print(f"{args.script}: {'ok' if rc == 0 else 'FAILED'}; transcript in {out / 'transcript.txt'}")
    return rc


def state_file(s: Session, name: str) -> Path:
    """Where MAME keeps a named save state: the session's own sta/ directory."""
    return s.dir / "sta" / "apple2gs" / f"{name}.sta"


def cmd_save(args) -> int:
    s = _session(args)
    f = state_file(s, args.state)
    before = f.stat().st_mtime_ns if f.exists() else None
    _ok(s.call("save", args.state), "save")
    if not f.exists() or f.stat().st_mtime_ns == before:
        raise Fail(f"MAME wrote no save state {f}\n{log_tail(s.dir)}")
    return 0


def cmd_load(args) -> int:
    s = _session(args)
    if not state_file(s, args.state).exists():
        raise Fail(f"no save state {args.state} in session {s.dir.name} ({state_file(s, args.state)})")
    _update_machine(s, cursor=None)        # the loaded machine's cursor is wherever it was
    _ok(s.call("load", args.state), "load")
    return 0


# CARD-ISA.md's names for the verbs the VM writes, as a2min's `verbs:` line
# (sim/a2min.cpp verb_name); any other prints as $xx
VERB_NAMES = {0x10: "HASH_INIT", 0x11: "HASH_STREAM", 0x12: "HASH_FINAL", 0x15: "HASH_PUSH",
              0x25: "RESERVE", 0x26: "GEOMETRY", 0x30: "LOOKUP", 0x40: "MARK", 0x41: "COMPACT",
              0x50: "ALU64"}


def card_counts(payload: str) -> tuple[int, list[tuple[str, int]]]:
    """harness.lua's `card` answer -- `accesses N`, then `XX N` a verb, hex,
    in order of first use -- as (accesses, [(name, count), ...])"""
    lines = payload.split("\n")
    accesses = int(lines[0].split()[1])
    verbs = []
    for ln in lines[1:]:
        if ln.strip():
            op, n = ln.split()
            v = int(op, 16)
            verbs.append((VERB_NAMES.get(v, f"${v:02X}"), int(n)))
    return accesses, verbs


def card_line(accesses: int, verbs: list[tuple[str, int]]) -> str:
    return f"card: {accesses} accesses; " + (", ".join(f"{k} {n}" for k, n in verbs) or "none")


def cmd_card(args) -> int:
    """The program's accesses to the card's registers since boot (or the last
    load) and each verb it wrote to CMD; --want NAME=N fails unless so"""
    accesses, verbs = card_counts(_ok(_session(args).call("card"), "card").payload.decode())
    line = card_line(accesses, verbs)
    print(line)
    have = dict(verbs, accesses=accesses)
    for w in args.want or []:
        name, eq, n = w.partition("=")
        key = name
        if name.startswith("$"):            # an opcode, any case: its name if it has one
            try:
                v = int(name[1:], 16)
            except ValueError:
                v = -1
            if not 0 <= v <= 0xFF:
                raise Fail(f"--want {w}: {name} is not an opcode $00-$FF")
            key = VERB_NAMES.get(v, f"${v:02X}")
        elif name not in VERB_NAMES.values() and name != "accesses":
            raise Fail(f"--want {w}: not a verb CARD-ISA.md names ({', '.join(VERB_NAMES.values())}), "
                       f"$xx, or accesses")
        if not eq or not n.isdigit():
            raise Fail(f"--want {w}: wants NAME=N, N a count")
        if have.get(key, 0) != int(n):
            raise Fail(f"wanted {name}={n}, got {have.get(key, 0)} ({line})")
    return 0


def cmd_ports(args) -> int:
    print(_ok(_session(args).call("ports"), "ports").payload.decode(), end="")
    return 0


CLICK_FRAMES = 3


def _mouse(s: Session, moves: list[tuple[int, int]], buttons: int, frames: int = 0) -> None:
    words = [str(buttons), str(frames), str(MOUSE_HOLD)] + [str(v) for mv in moves for v in mv]
    _ok(s.call("mouse", *words, timeout_wall=60), "mouse")


def _machine(s: Session) -> dict:
    return json.loads((s.dir / "machine.json").read_text())


def _update_machine(s: Session, **kv) -> None:
    """Set keys in machine.json; a value of None removes its key."""
    m = _machine(s)
    for k, v in kv.items():
        if v is None:
            m.pop(k, None)
        else:
            m[k] = v
    (s.dir / "machine.json").write_text(json.dumps(m, indent=2) + "\n")


def _scale(s: Session) -> tuple[float, float]:
    sc = _machine(s).get("scale")
    return (float(sc[0]), float(sc[1])) if sc else DEFAULT_SCALE


def calibrate(s: Session) -> tuple[float, float]:
    """Counts per pixel: the cursor found in raw shots at two moves from home."""
    from PIL import Image
    d = s.dir / "calibrate"
    shots = []
    for name, moves in (("home", [HOME]), ("b", [HOME, *plan_steps(*CAL_B)]), ("c", [HOME, *plan_steps(*CAL_C)])):
        _mouse(s, moves, 0)
        with Image.open(shot(s, d / f"{name}.png", raw=True)) as im:
            shots.append(im.convert("RGB"))
    _update_machine(s, cursor=list(CAL_C))
    scale = scale_from(*shots, (CAL_C[0] - CAL_B[0], CAL_C[1] - CAL_B[1]))
    _update_machine(s, scale=list(scale))
    return scale


def _ints(args, n: int, usage: str) -> list[int]:
    try:
        if len(args.coords) == n:
            return [int(c) for c in args.coords]
    except ValueError:
        pass
    raise Fail(f"usage: a2gs {usage}")


def _move_to(s: Session, x: int, y: int, scale: tuple[float, float]) -> None:
    """The button up, home, then steps to screen pixel (x, y)."""
    _mouse(s, plan_moves(x, y, scale), 0)
    _update_machine(s, cursor=list(to_counts(x, y, scale)))


def _held_to(s: Session, counts: tuple[int, int]) -> None:
    """The button down, steps from where the last mouse command left the cursor."""
    at = _machine(s).get("cursor")
    if at is None:
        raise Fail("no record of where the cursor is (a load forgets it): "
                   "mouse move or mouse down at a point first")
    _mouse(s, plan_steps(counts[0] - at[0], counts[1] - at[1]), 1)
    _update_machine(s, cursor=list(counts))


def cmd_mouse(args) -> int:
    s = _session(args)
    scale = _scale(s)
    usage = {"move": "mouse move X Y", "click": "mouse click [X Y]", "down": "mouse down [X Y]",
             "up": "mouse up [X Y]", "drag": "mouse drag X1 Y1 X2 Y2", "calibrate": "mouse calibrate"}
    act = args.action
    n = {"move": [2], "drag": [4], "calibrate": [0]}.get(act, [0, 2])
    if len(args.coords) not in n:
        raise Fail(f"usage: a2gs {usage[act]}")
    xy = _ints(args, len(args.coords), usage[act])
    try:
        pts = [to_counts(xy[i], xy[i + 1], scale) for i in range(0, len(xy), 2)]
    except ValueError as e:
        raise Fail(str(e))
    if act == "calibrate":
        sx, sy = calibrate(s)
        print(f"scale {sx:g} {sy:g} counts per pixel, in {s.dir / 'machine.json'}")
        return 0
    if act == "up" and pts:
        _held_to(s, pts[0])
    elif act != "up" and pts:
        _move_to(s, xy[0], xy[1], scale)
    if act in ("click", "down", "drag"):
        _mouse(s, [], 1, CLICK_FRAMES)
    if act == "drag":
        _held_to(s, pts[1])
    if act in ("click", "up", "drag"):
        _mouse(s, [], 0)
    return 0

def parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(prog="a2gs", description="Drive an emulated Apple IIgs (MAME, the a2nix card).")
    sub = p.add_subparsers(dest="cmd", required=True)

    def add(name, fn, help):
        c = sub.add_parser(name, help=help)
        c.add_argument("--name", help="the session (default: the latest started)")
        c.set_defaults(fn=fn)
        return c

    c = add("start", cmd_start, "start a machine")
    c.add_argument("--ram", default="8M")
    c.add_argument("--card-slot", type=int, choices=range(1, 8))
    c.add_argument("--no-card", action="store_true")
    c.add_argument("--disk", action="append", help="a disk image: the first in flop3, a second in flop4")
    c.add_argument("--window", action="store_true", help="a window, at real speed (default: headless, unthrottled)")
    c.add_argument("--keep", action="store_true", help="reuse this session's disks and settings")
    add("stop", cmd_stop, "stop a machine")
    add("status", cmd_status, "how a machine was started, and its emulated time")
    c = add("peek", cmd_peek, "read memory (24-bit address), printed as hex")
    c.add_argument("addr")
    c.add_argument("len", nargs="?", default="1")
    c = add("poke", cmd_poke, "write memory")
    c.add_argument("addr")
    c.add_argument("hex")
    c = add("sleep", cmd_sleep, "run for SECONDS of emulated time")
    c.add_argument("seconds")
    c = add("shot", cmd_shot, "a screenshot, PNG (2x vertically unless --raw)")
    c.add_argument("file")
    c.add_argument("--raw", action="store_true")
    c = add("log", cmd_log, "the tail of MAME's log")
    c.add_argument("-n", type=int, default=20)
    c = add("type", cmd_type, "type text (\\r Return, \\t Tab, \\e Esc, \\\\ backslash)")
    c.add_argument("text")
    c = add("key", cmd_key, "press keys: Return, Ctrl+OpenApple+Esc, ...")
    c.add_argument("chords", nargs="+")
    c = add("text", cmd_text, "the text screen, decoded")
    c.add_argument("--raw", action="store_true", help="the text page in any mode, rows unstripped")
    c = add("wait-text", cmd_wait_text, "wait until a regex matches the text screen")
    c.add_argument("regex")
    c.add_argument("--timeout", default="60", help="emulated seconds (default 60)")
    c.add_argument("--wall-cap", help="wall-clock seconds (default 30 + 2 x timeout)")
    c = add("wait-mode", cmd_wait_mode, "wait until the display is in a mode")
    c.add_argument("mode", choices=["text40", "text80", "shr", "graphics"])
    c.add_argument("--timeout", default="60", help="emulated seconds (default 60)")
    c.add_argument("--wall-cap", help="wall-clock seconds (default 30 + 2 x timeout)")
    c = add("run", cmd_run, "run an a2gs script")
    c.add_argument("script")
    c.add_argument("--out", help="where $OUT and transcript.txt go")
    c = add("save", cmd_save, "a save state (refused once a program has used the card)")
    c.add_argument("state")
    c = add("load", cmd_load, "load a save state")
    c.add_argument("state")
    add("ports", cmd_ports, "MAME's input fields, for keys.py")
    c = add("card", cmd_card, "the program's accesses to the card's registers, and its verbs by name")
    c.add_argument("--want", action="append", metavar="NAME=N",
                   help="fail unless the count is N: a verb (HASH_PUSH), $xx, or accesses")
    c = add("mouse", cmd_mouse, "the mouse, in pixels of the 640 x 200 screen: move X Y, "
            "click [X Y], down [X Y], up [X Y], drag X1 Y1 X2 Y2, calibrate")
    c.add_argument("action", choices=["move", "click", "down", "up", "drag", "calibrate"])
    c.add_argument("coords", nargs="*")
    return p


def main(argv: list[str] | None = None) -> int:
    args = parser().parse_args(argv)
    try:
        return args.fn(args)
    except (Fail, MachineDead, WallTimeout, sess.SessionRunning, sess.Refused, FileNotFoundError) as e:
        print(f"a2gs {args.cmd}: {e}", file=sys.stderr)
        return 1
