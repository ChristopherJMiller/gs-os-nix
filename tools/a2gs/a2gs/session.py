"""Sessions: one emulated IIgs each, in $A2GS_ROOT/<name>/.

A session directory holds the pid, MAME's log, machine.json (how it was
started), writable copies of its disks, and MAME's own directories, so a
session starts from what Nix built rather than from what the last one left
(docs/RUNNING.md, Route 3).
"""
from __future__ import annotations

import json
import os
import shutil
import signal
import subprocess
import time
from pathlib import Path

from .proto import MachineDead, Session, log_tail, pid_alive

MAME_DIRS = ("nvram", "cfg", "snap", "sta", "diff")


class SessionRunning(RuntimeError):
    pass


def root() -> Path:
    base = os.environ.get("A2GS_ROOT") or os.path.join(os.environ.get("XDG_RUNTIME_DIR") or "/tmp", "a2gs")
    return Path(base)


def mame_argv(mame: str, sdir: Path, ram: str, card_slot: int | None, disks: list[Path],
              window: bool, rompath: str, lua: str) -> list[str]:
    argv = [mame, "apple2gs", "-ramsize", ram]
    if card_slot is not None:
        argv += [f"-sl{card_slot}", "a2nix"]
    for flag, disk in zip(("-flop3", "-flop4"), disks):
        argv += [flag, str(disk)]
    if window:
        argv += ["-window", "-nomaximize", "-throttle", "-sound", "none"]
    else:
        argv += ["-video", "none", "-sound", "none", "-nothrottle"]
    argv += ["-noreadconfig", "-skip_gameinfo", "-rompath", rompath, "-autoboot_script", lua,
             "-nvram_directory", str(sdir / "nvram"), "-cfg_directory", str(sdir / "cfg"),
             "-snapshot_directory", str(sdir / "snap"), "-state_directory", str(sdir / "sta"),
             "-diff_directory", str(sdir / "diff")]
    return argv


def mame_env(env: dict[str, str], ctl: Path, card_slot: int | None = None) -> dict[str, str]:
    """MAME's environment: the caller's, less LD_LIBRARY_PATH (the owner's
    login points it at a host alsa-lib built for a newer glibc, and MAME
    dies at start: GLIBC_2.43 not found), plus where the commands are and
    the card's slot (harness.lua watches its registers)."""
    out = {k: v for k, v in env.items() if k not in ("LD_LIBRARY_PATH", "A2GS_CARD_SLOT")}
    out["A2GS_CTL"] = str(ctl)
    if card_slot is not None:
        out["A2GS_CARD_SLOT"] = str(card_slot)
    return out


def bram_fixture(card_slot: int | None) -> Path | None:
    """The battery RAM a session starts from: with the card in slot 4, the
    Control Panel's slot 4 set to Your Card (tools/a2gs/bram/README), or
    MAME's own defaults (None), where slot 4 is the mouse port and the card's
    registers read the floating bus (docs/EMULATOR.md)."""
    if card_slot != 4:
        return None
    base = Path(os.environ.get("A2GS_BRAM_DIR") or Path(__file__).resolve().parent.parent / "bram")
    f = base / "slot4-card.rtc"
    return f if f.exists() else None


def session_dir(name: str) -> Path:
    return root() / name


def latest() -> str:
    r = root()
    dirs = [d for d in r.iterdir() if (d / "machine.json").exists()] if r.exists() else []
    if not dirs:
        raise FileNotFoundError(f"no a2gs session under {r}: run `a2gs start` first")
    return max(dirs, key=lambda d: (d / "machine.json").stat().st_mtime).name


def start(name: str, ram: str, card_slot: int | None, disks: list[Path], window: bool,
          keep: bool, wait_ready: bool = True, ready_timeout: float = 60.0) -> Session:
    sdir = session_dir(name)
    s = Session(sdir)
    if sdir.exists():
        if s.alive():
            raise SessionRunning(f"session {name} is running, pid {s.pid()}: `a2gs stop --name {name}` first")
        if not keep:
            shutil.rmtree(sdir)                     # stale: a killed run left it
    for d in ("disk", "ctl") + MAME_DIRS:
        (sdir / d).mkdir(parents=True, exist_ok=True)
    for f in (sdir / "ctl").iterdir():              # commands never outlive their machine
        f.unlink()
    copies = []
    for src in disks:
        dst = sdir / "disk" / Path(src).name
        if not (keep and dst.exists()):
            shutil.copyfile(src, dst)
            dst.chmod(0o644)
        copies.append(dst)
    bram = bram_fixture(card_slot)
    rtc = sdir / "nvram" / "apple2gs" / "rtc"
    if bram and not (keep and rtc.exists()):
        rtc.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(bram, rtc)
        rtc.chmod(0o644)
    machine = {"name": name, "ram": ram, "card_slot": card_slot, "window": window,
               "bram": str(bram) if bram else None,
               "disks": [str(d) for d in disks], "copies": [str(c) for c in copies]}
    (sdir / "machine.json").write_text(json.dumps(machine, indent=1) + "\n")
    argv = mame_argv(os.environ["A2GS_MAME"], sdir, ram, card_slot, copies, window,
                     os.environ["A2GS_ROMPATH"], os.environ["A2GS_LUA"])
    (sdir / "argv").write_text("\n".join(argv) + "\n")
    with open(sdir / "mame.log", "wb") as log:
        p = subprocess.Popen(argv, env=mame_env(dict(os.environ), sdir / "ctl", card_slot), cwd=sdir,
                             stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT,
                             start_new_session=True)
    (sdir / "pid").write_text(f"{p.pid}\n")
    if wait_ready:
        deadline = time.monotonic() + ready_timeout
        while True:
            if p.poll() is not None:
                raise MachineDead(f"MAME exited with {p.returncode} at start\n{log_tail(sdir)}")
            try:
                s.call("time", timeout_wall=2.0)
                break
            except Exception:
                if time.monotonic() > deadline:
                    raise
    return s


def stop(name: str, timeout: float = 10.0) -> None:
    s = Session(session_dir(name))
    pid = s.pid()
    if pid is None or not pid_alive(pid):
        return
    try:
        s.call("quit", timeout_wall=timeout)
    except Exception:
        pass
    deadline = time.monotonic() + timeout
    while pid_alive(pid) and time.monotonic() < deadline:
        time.sleep(0.05)
    for sig in (signal.SIGTERM, signal.SIGKILL):
        if not pid_alive(pid):
            break
        os.kill(pid, sig)
        time.sleep(0.5)


def status(name: str) -> dict:
    sdir = session_dir(name)
    s = Session(sdir)
    out = json.loads((sdir / "machine.json").read_text())
    out["pid"] = s.pid()
    out["running"] = s.alive()
    if out["running"]:
        out["time"] = s.call("time").time
    return out
