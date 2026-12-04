"""The command channel to MAME's Lua side (tools/a2gs/harness.lua).

A command is a file ctl/cmd.NNNNNN: the verb on its first line, then each
argument on a line of its own, hex-encoded, so text with newlines or braces
crosses unchanged. It is written as cmd.NNNNNN.tmp and renamed, so Lua never
reads half a command. Lua answers into rsp.NNNNNN the same way:

    ok <emulated seconds>\\n<payload bytes>
    err <emulated seconds> <message>\\n

NNNNNN counts from 1 per session, kept in ctl/seq under a lock, so two a2gs
processes talking to one machine never reuse a number. Lua answers them in
order, one a frame at most.
"""
from __future__ import annotations

import fcntl
import os
import time
from dataclasses import dataclass
from pathlib import Path


class MachineDead(RuntimeError):
    """MAME is not running: the message carries the tail of its log."""


class WallTimeout(RuntimeError):
    """No answer within the wall-clock cap, though MAME is still running."""


@dataclass
class Rsp:
    ok: bool
    time: float
    message: str
    payload: bytes


def encode_cmd(verb: str, args: list[bytes]) -> bytes:
    return b"".join([verb.encode() + b"\n"] + [a.hex().encode() + b"\n" for a in args])


def decode_cmd(raw: bytes) -> tuple[str, list[bytes]]:
    lines = raw.split(b"\n")
    if lines and lines[-1] == b"":
        lines.pop()
    return lines[0].decode(), [bytes.fromhex(l.decode()) for l in lines[1:]]


def decode_rsp(raw: bytes) -> Rsp:
    head, _, payload = raw.partition(b"\n")
    words = head.decode().split(" ", 2)
    if words[0] == "ok":
        return Rsp(True, float(words[1]), "", payload)
    if words[0] == "err":
        return Rsp(False, float(words[1]), words[2] if len(words) > 2 else "", b"")
    raise ValueError(f"not a response: {head!r}")


def pid_alive(pid: int) -> bool:
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return False
    except PermissionError:
        return True
    # a zombie (exited, not yet reaped by the a2gs that started it) is not running
    try:
        with open(f"/proc/{pid}/stat") as f:
            return f.read().split(")")[-1].split()[0] != "Z"
    except OSError:
        return True


def log_tail(sdir: Path, n: int = 20) -> str:
    try:
        lines = (sdir / "mame.log").read_text(errors="replace").splitlines()
    except OSError:
        return "(no mame.log)"
    return "\n".join(lines[-n:])


class Session:
    """One running machine, by its session directory."""

    def __init__(self, sdir: Path):
        self.dir = Path(sdir)
        self.ctl = self.dir / "ctl"

    def pid(self) -> int | None:
        try:
            return int((self.dir / "pid").read_text().strip())
        except (OSError, ValueError):
            return None

    def alive(self) -> bool:
        p = self.pid()
        return p is not None and pid_alive(p)

    def next_seq(self) -> int:
        with open(self.ctl / "seq", "a+") as f:
            fcntl.flock(f, fcntl.LOCK_EX)
            f.seek(0)
            text = f.read().strip()
            n = int(text) + 1 if text else 1
            f.seek(0)
            f.truncate()
            f.write(str(n))
        return n

    def call(self, verb: str, *args: bytes | str, timeout_wall: float = 30.0) -> Rsp:
        if not self.alive():
            raise MachineDead(f"the machine is not running\n{log_tail(self.dir)}")
        seq = f"{self.next_seq():06d}"
        tmp = self.ctl / f"cmd.{seq}.tmp"
        tmp.write_bytes(encode_cmd(verb, [a.encode() if isinstance(a, str) else a for a in args]))
        os.rename(tmp, self.ctl / f"cmd.{seq}")
        rsp = self.ctl / f"rsp.{seq}"
        deadline = time.monotonic() + timeout_wall
        next_check = 0.0
        while True:
            if rsp.exists():
                out = decode_rsp(rsp.read_bytes())
                rsp.unlink()
                return out
            now = time.monotonic()
            if now >= next_check:
                if not self.alive():
                    raise MachineDead(f"the machine stopped\n{log_tail(self.dir)}")
                next_check = now + 0.2
            if now > deadline:
                raise WallTimeout(f"no answer to {verb} in {timeout_wall:.0f} s\n{log_tail(self.dir)}")
            time.sleep(0.005)
