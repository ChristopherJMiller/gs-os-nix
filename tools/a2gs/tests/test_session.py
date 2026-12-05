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
    copy = s.dir / "disk" / "flop3.po"
    assert copy.read_bytes() == src.read_bytes()
    assert stat.S_IMODE(copy.stat().st_mode) == 0o644


def test_env_headless_needs_no_display():
    # -video none still has SDL open the desktop's display: with none to
    # give, MAME exits at start ("The video driver did not add any displays")
    desk = {"DISPLAY": ":0", "WAYLAND_DISPLAY": "wayland-0"}
    assert session.mame_env(desk, ctl=Path("/c"))["SDL_VIDEODRIVER"] == "dummy"
    assert "SDL_VIDEODRIVER" not in session.mame_env(desk, ctl=Path("/c"), window=True)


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


# The final review's findings (2026-12-03).

@pytest.mark.parametrize("name", ["/tmp/x", ".", "..", "a/b", "", "-x", "~"])
def test_a_name_is_not_a_path(tmp_path, monkeypatch, name):
    monkeypatch.setenv("A2GS_ROOT", str(tmp_path / "root"))
    with pytest.raises(session.Refused, match="not a session name"):
        session.session_dir(name)


def test_start_leaves_a_directory_it_did_not_make(tmp_path, monkeypatch):
    mine = tmp_path / "root" / "t"
    mine.mkdir(parents=True)
    (mine / "keep.txt").write_text("mine")
    with pytest.raises(session.Refused, match="not an a2gs session"):
        _start(tmp_path, monkeypatch, 4)
    assert (mine / "keep.txt").read_text() == "mine"


def test_two_disks_of_one_name_both_kept(tmp_path, monkeypatch):
    a, b = tmp_path / "a" / "boot.po", tmp_path / "b" / "boot.po"
    for f, fill in ((a, b"\1"), (b, b"\2")):
        f.parent.mkdir()
        f.write_bytes(fill * 1024)
    _start(tmp_path, monkeypatch, 4)                # the environment; then a session of two disks
    s = session.start("u", ram="8M", card_slot=4, disks=[a, b], window=False,
                      keep=False, wait_ready=False)
    argv = (s.dir / "argv").read_text().split("\n")
    flop3, flop4 = Path(argv[argv.index("-flop3") + 1]), Path(argv[argv.index("-flop4") + 1])
    assert flop3.read_bytes() == a.read_bytes()
    assert flop4.read_bytes() == b.read_bytes()


def test_a_card_slot_without_battery_ram_refused(tmp_path, monkeypatch):
    with pytest.raises(session.Refused, match="slot 5"):
        _start(tmp_path, monkeypatch, 5)


def test_latest_is_the_last_started(tmp_path, monkeypatch):
    monkeypatch.setenv("A2GS_ROOT", str(tmp_path))
    for when, n in ((1000, "t"), (1001, "u")):
        (tmp_path / n).mkdir()
        for f in ("machine.json", "pid", "argv"):
            (tmp_path / n / f).write_text("{}\n" if f == "machine.json" else "1\n")
            os.utime(tmp_path / n / f, (when, when))
    os.utime(tmp_path / "t" / "machine.json", (2000, 2000))   # a mouse command on t
    assert session.latest() == "u"


def test_a_start_that_never_answers_is_stopped(tmp_path, monkeypatch):
    import sys
    from a2gs.proto import WallTimeout, pid_alive
    fake = tmp_path / "mame"
    fake.write_text(f"#!{sys.executable}\nimport time\ntime.sleep(60)\n")
    fake.chmod(0o755)
    _start(tmp_path, monkeypatch, 4)
    monkeypatch.setenv("A2GS_MAME", str(fake))
    with pytest.raises(WallTimeout, match="stopped"):
        session.start("u", ram="8M", card_slot=4, disks=[tmp_path / "store" / "boot.po"],
                      window=False, keep=False, wait_ready=True, ready_timeout=1)
    assert not pid_alive(int((tmp_path / "root" / "u" / "pid").read_text()))


def test_a_third_disk_refused(tmp_path, monkeypatch):
    _start(tmp_path, monkeypatch, 4)
    d = tmp_path / "store" / "boot.po"
    with pytest.raises(session.Refused, match="two drives"):
        session.start("u", ram="8M", card_slot=4, disks=[d, d, d], window=False,
                      keep=False, wait_ready=False)


def test_env_watches_the_cards_slot_or_slot_4():
    # harness.lua counts the program's accesses to the watched slot: the
    # card's, or with no card slot 4, where it would be -- so that "the VM
    # never touched it" is a count (card on MAME, Task 2). "Card used" (save's
    # refusal) stays the card's alone.
    with_card = session.mame_env({}, ctl=Path("/c"), card_slot=4)
    assert with_card["A2GS_WATCH_SLOT"] == "4" and with_card["A2GS_CARD_SLOT"] == "4"
    no_card = session.mame_env({"A2GS_WATCH_SLOT": "2"}, ctl=Path("/c"), card_slot=None)
    assert no_card["A2GS_WATCH_SLOT"] == "4" and "A2GS_CARD_SLOT" not in no_card
