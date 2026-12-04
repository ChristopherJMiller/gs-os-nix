"""a2gs's commands (docs/RUNNING.md, Route 3).

Every command but `start` talks to a session, by default the latest one
started. A command that cannot do what it was asked exits non-zero and says
what it saw: the machine's state, the emulated time, MAME's log.
"""
from __future__ import annotations

import argparse
import json
import os
import shutil
import sys
import time
from pathlib import Path

from . import session as sess
from .proto import MachineDead, Session, WallTimeout, log_tail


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
    name = args.name or sess.latest()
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
    return p


def main(argv: list[str] | None = None) -> int:
    args = parser().parse_args(argv)
    try:
        return args.fn(args)
    except (Fail, MachineDead, WallTimeout, sess.SessionRunning, FileNotFoundError) as e:
        print(f"a2gs {args.cmd}: {e}", file=sys.stderr)
        return 1
