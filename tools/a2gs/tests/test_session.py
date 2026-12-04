"""Starting MAME: its command line, its environment, the session's disk copies (session.py)."""
import os
import shutil
import stat
from pathlib import Path

import pytest

from a2gs import session


def _argv(tmp_path, **kw):
    opts = dict(mame="mame", sdir=tmp_path, ram="8M", card_slot=4,
                disks=[tmp_path / "disk" / "boot.po"], window=False,
                rompath="/roms", lua="/h.lua")
    opts.update(kw)
    return session.mame_argv(**opts)


def test_mame_argv(tmp_path):
    argv = _argv(tmp_path)
    disk = str(tmp_path / "disk" / "boot.po")
    want = ["apple2gs", "-ramsize", "8M", "-sl4", "a2nix", "-flop3", disk]
    i = argv.index("apple2gs")
    assert argv[i:i + len(want)] == want
    for flag in ("-noreadconfig", "-skip_gameinfo", "-nothrottle"):
        assert flag in argv
    assert argv[argv.index("-video") + 1] == "none"
    assert argv[argv.index("-sound") + 1] == "none"
    assert argv[argv.index("-autoboot_script") + 1] == "/h.lua"
    assert argv[argv.index("-rompath") + 1] == "/roms"
    for d in ("-nvram_directory", "-cfg_directory", "-snapshot_directory",
              "-state_directory", "-diff_directory"):
        assert Path(argv[argv.index(d) + 1]).parent == tmp_path


def test_mame_argv_no_card(tmp_path):
    assert not any(a.startswith("-sl") for a in _argv(tmp_path, card_slot=None))


def test_mame_argv_second_disk(tmp_path):
    argv = _argv(tmp_path, disks=[Path("/a.po"), Path("/b.po")])
    assert argv[argv.index("-flop3") + 1] == "/a.po"
    assert argv[argv.index("-flop4") + 1] == "/b.po"


def test_mame_argv_window(tmp_path):
    argv = _argv(tmp_path, window=True)
    assert "-window" in argv and "-throttle" in argv
    assert "-video" not in argv and "-nothrottle" not in argv


def test_env_clears_ld_library_path():
    env = session.mame_env({"LD_LIBRARY_PATH": "/x", "HOME": "/h"}, ctl=Path("/c"))
    assert "LD_LIBRARY_PATH" not in env
    assert env["HOME"] == "/h"
    assert env["A2GS_CTL"] == "/c"


def test_disk_copied_writable(tmp_path, monkeypatch):
    src = tmp_path / "store" / "boot.po"
    src.parent.mkdir()
    src.write_bytes(b"\0" * 1024)
    src.chmod(0o444)
    monkeypatch.setenv("A2GS_ROOT", str(tmp_path / "root"))
    monkeypatch.setenv("A2GS_MAME", shutil.which("true"))
    monkeypatch.setenv("A2GS_ROMPATH", "/roms")
    monkeypatch.setenv("A2GS_LUA", "/h.lua")
    s = session.start("t", ram="8M", card_slot=4, disks=[src], window=False,
                      keep=False, wait_ready=False)
    copy = s.dir / "disk" / "boot.po"
    assert copy.read_bytes() == src.read_bytes()
    assert stat.S_IMODE(copy.stat().st_mode) == 0o644


def test_env_names_card_slot():
    assert session.mame_env({}, ctl=Path("/c"), card_slot=4)["A2GS_CARD_SLOT"] == "4"
    assert "A2GS_CARD_SLOT" not in session.mame_env({}, ctl=Path("/c"), card_slot=None)


def _start(tmp_path, monkeypatch, card_slot):
    src = tmp_path / "store" / "boot.po"
    src.parent.mkdir(exist_ok=True)
    src.write_bytes(b"\0" * 1024)
    bram = tmp_path / "bram"
    bram.mkdir(exist_ok=True)
    (bram / "slot4-card.rtc").write_bytes(bytes(range(256)))
    monkeypatch.setenv("A2GS_BRAM_DIR", str(bram))
    monkeypatch.setenv("A2GS_ROOT", str(tmp_path / "root"))
    monkeypatch.setenv("A2GS_MAME", shutil.which("true"))
    monkeypatch.setenv("A2GS_ROMPATH", "/roms")
    monkeypatch.setenv("A2GS_LUA", "/h.lua")
    return session.start("t", ram="8M", card_slot=card_slot, disks=[src], window=False,
                         keep=False, wait_ready=False)


def test_bram_with_the_card_in_slot_4(tmp_path, monkeypatch):
    s = _start(tmp_path, monkeypatch, 4)
    assert (s.dir / "nvram" / "apple2gs" / "rtc").read_bytes() == bytes(range(256))


def test_no_bram_without_the_card(tmp_path, monkeypatch):
    s = _start(tmp_path, monkeypatch, None)
    assert not (s.dir / "nvram" / "apple2gs" / "rtc").exists()
