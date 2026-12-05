"""CLI refusals that need no machine (cli.py)."""
import json

import pytest

from a2gs import cli


def test_load_refuses_a_state_the_session_lacks(tmp_path, monkeypatch, capsys):
    monkeypatch.setenv("A2GS_ROOT", str(tmp_path))
    (tmp_path / "t").mkdir()
    (tmp_path / "t" / "machine.json").write_text(json.dumps({"name": "t"}))
    assert cli.main(["load", "nope", "--name", "t"]) == 1
    err = capsys.readouterr().err
    assert "no save state nope" in err
    assert "not running" not in err          # refused before asking MAME


def _session_dir(tmp_path, monkeypatch, **machine):
    monkeypatch.setenv("A2GS_ROOT", str(tmp_path))
    (tmp_path / "t").mkdir()
    (tmp_path / "t" / "machine.json").write_text(json.dumps({"name": "t", **machine}))


def test_mouse_off_the_screen_refused(tmp_path, monkeypatch, capsys):
    _session_dir(tmp_path, monkeypatch)
    assert cli.main(["mouse", "move", "640", "5", "--name", "t"]) == 1
    err = capsys.readouterr().err
    assert "off the 640 x 200 screen" in err and "not running" not in err


def test_mouse_up_elsewhere_needs_a_known_cursor(tmp_path, monkeypatch, capsys):
    _session_dir(tmp_path, monkeypatch)
    assert cli.main(["mouse", "up", "10", "10", "--name", "t"]) == 1
    err = capsys.readouterr().err
    assert "where the cursor is" in err and "not running" not in err


def test_mouse_wants_its_coordinates(tmp_path, monkeypatch, capsys):
    _session_dir(tmp_path, monkeypatch)
    assert cli.main(["mouse", "drag", "1", "2", "3", "--name", "t"]) == 1
    assert "usage: a2gs mouse drag X1 Y1 X2 Y2" in capsys.readouterr().err


def test_load_forgets_the_cursor(tmp_path, monkeypatch, capsys):
    _session_dir(tmp_path, monkeypatch, cursor=[5, 5])
    (tmp_path / "t" / "sta" / "apple2gs").mkdir(parents=True)
    (tmp_path / "t" / "sta" / "apple2gs" / "s.sta").write_bytes(b"")
    cli.main(["load", "s", "--name", "t"])                      # MAME is not running: fails after
    assert "cursor" not in json.loads((tmp_path / "t" / "machine.json").read_text())


# The final review's findings (2026-12-03).

def test_start_refuses_a_path_as_its_name(tmp_path, monkeypatch, capsys):
    import shutil
    monkeypatch.setenv("A2GS_ROOT", str(tmp_path / "root"))
    for k, v in (("A2GS_MAME", shutil.which("true")), ("A2GS_ROMPATH", "/roms"), ("A2GS_LUA", "/h.lua")):
        monkeypatch.setenv(k, v)
    victim = tmp_path / "victim"
    victim.mkdir()
    (victim / "keep.txt").write_text("mine")
    disk = tmp_path / "boot.po"
    disk.write_bytes(b"\0" * 1024)
    assert cli.main(["start", "--name", str(victim), "--disk", str(disk)]) == 1
    assert (victim / "keep.txt").read_text() == "mine"
    assert "not a session name" in capsys.readouterr().err


def test_stop_of_no_such_session(tmp_path, monkeypatch, capsys):
    monkeypatch.setenv("A2GS_ROOT", str(tmp_path))
    (tmp_path / "t").mkdir()
    (tmp_path / "t" / "machine.json").write_text("{}")
    assert cli.main(["stop", "--name", "nosuch"]) == 1
    assert "no session nosuch" in capsys.readouterr().err


def test_a_script_can_type_a_leading_dash(tmp_path, monkeypatch):
    _session_dir(tmp_path, monkeypatch)
    rc, out = cli.in_process("t")(["type", "--", "-1\\r"])
    assert rc == 1 and "not running" in out, out    # past argparse, to the (absent) machine


def test_wait_text_matches_the_screen_as_seen(monkeypatch):
    # A row is 80 columns, blanks after its text, as `a2gs text` prints it
    # stripped: `(?m)^3$` is an answer alone on its line (plan 2, Task 9).
    import types
    rows = ["nix> 1 + 2".ljust(80), "3".ljust(80), "nix>".ljust(80)]
    monkeypatch.setattr(cli, "_session", lambda args: types.SimpleNamespace(call=lambda *a: None))
    monkeypatch.setattr(cli, "_ok", lambda reply, what: types.SimpleNamespace(time=0.0))
    monkeypatch.setattr(cli, "screen_of", lambda s: ("text80", rows, 0.0))
    args = types.SimpleNamespace(regex="(?m)^3$", timeout="0", wall_cap="0", name="t")
    assert cli.cmd_wait_text(args) == 0


def test_wait_text_says_when_it_matched(monkeypatch, capsys):
    # the emulated time of the screen that matched: a caller timing the
    # machine (scripts/a2gs-repl.py) needs no second call, which would cost
    # emulated seconds at MAME's speed (plan 2, Task 10)
    import types
    monkeypatch.setattr(cli, "_session", lambda args: types.SimpleNamespace(call=lambda *a: None))
    monkeypatch.setattr(cli, "_ok", lambda reply, what: types.SimpleNamespace(time=40.0))
    monkeypatch.setattr(cli, "screen_of", lambda s: ("text80", ["nix>".ljust(80)], 45.125))
    args = types.SimpleNamespace(regex="(?m)^nix>$", timeout="0", wall_cap="0", name="t")
    assert cli.cmd_wait_text(args) == 0
    assert capsys.readouterr().out == "at 45.125 s\n"


def test_type_says_when_it_was_typed(monkeypatch, capsys):
    # post is answered once the text is all typed: its time is when the last
    # key went in, the start of what scripts/a2gs-repl.py times (Task 10)
    import types
    monkeypatch.setattr(cli, "_session", lambda args: types.SimpleNamespace(call=lambda *a, **k: None))
    monkeypatch.setattr(cli, "_ok", lambda reply, what: types.SimpleNamespace(time=12.5))
    assert cli.cmd_type(types.SimpleNamespace(text="1 + 2\\r", name="t")) == 0
    assert capsys.readouterr().out == "at 12.500 s\n"


def test_wait_mode_waits_for_the_display(monkeypatch, capsys):
    # After Ctrl-D the VM quits and GS/OS's Program Launcher takes the display
    # in super hi-res; a hung VM, the monitor and GS/OS's system death stay in
    # text (plan 2, final review). wait-mode waits for the mode and says when.
    import types
    modes = iter(["text80", "text80", "shr"])
    monkeypatch.setattr(cli, "_session", lambda args: types.SimpleNamespace(call=lambda *a: None))
    monkeypatch.setattr(cli, "_ok", lambda reply, what: types.SimpleNamespace(time=50.0))
    monkeypatch.setattr(cli, "screen_of", lambda s: (next(modes), [], 51.5))
    monkeypatch.setattr(cli.time, "sleep", lambda s: None)
    args = types.SimpleNamespace(mode="shr", timeout="30", wall_cap=None, name="t")
    assert cli.cmd_wait_mode(args) == 0
    assert capsys.readouterr().out == "at 51.500 s\n"


def test_wait_mode_fails_saying_the_mode(monkeypatch):
    import types
    monkeypatch.setattr(cli, "_session", lambda args: types.SimpleNamespace(call=lambda *a: None))
    monkeypatch.setattr(cli, "_ok", lambda reply, what: types.SimpleNamespace(time=0.0))
    monkeypatch.setattr(cli, "screen_of", lambda s: ("text80", ["Could not handle error $0201 FF02"], 31.0))
    monkeypatch.setattr(cli.time, "sleep", lambda s: None)
    args = types.SimpleNamespace(mode="shr", timeout="30", wall_cap=None, name="t")
    with pytest.raises(cli.Fail, match=r"not shr: 30 emulated seconds passed .*mode text80\)\nCould not handle"):
        cli.cmd_wait_mode(args)


def _card_reply(monkeypatch, payload: bytes):
    import types
    monkeypatch.setattr(cli, "_session", lambda args: types.SimpleNamespace(call=lambda *a: None))
    monkeypatch.setattr(cli, "_ok", lambda reply, what: types.SimpleNamespace(time=9.0, payload=payload))


def test_card_names_the_verbs(monkeypatch, capsys):
    # harness.lua answers the program's accesses to the watched slot, then
    # each verb written to CMD (hex opcode, count) in order of first use;
    # the names are CARD-ISA.md's, as a2min's `verbs:` line (card on MAME, Task 2)
    import types
    _card_reply(monkeypatch, b"accesses 4397\n15 256\n10 1\n12 1\n")
    assert cli.cmd_card(types.SimpleNamespace(want=None, name="t")) == 0
    assert capsys.readouterr().out == "card: 4397 accesses; HASH_PUSH 256, HASH_INIT 1, HASH_FINAL 1\n"


def test_card_with_no_work(monkeypatch, capsys):
    import types
    _card_reply(monkeypatch, b"accesses 0\n")
    assert cli.cmd_card(types.SimpleNamespace(want=None, name="t")) == 0
    assert capsys.readouterr().out == "card: 0 accesses; none\n"


def test_card_unnamed_verb_in_hex(monkeypatch, capsys):
    import types
    _card_reply(monkeypatch, b"accesses 3\nff 1\n")
    assert cli.cmd_card(types.SimpleNamespace(want=None, name="t")) == 0
    assert capsys.readouterr().out == "card: 3 accesses; $FF 1\n"


def test_card_want_names_what_differs(monkeypatch):
    import types
    _card_reply(monkeypatch, b"accesses 4397\n15 256\n10 1\n12 1\n")
    with pytest.raises(cli.Fail, match=r"wanted HASH_PUSH=1, got 256 \(card: 4397 accesses; HASH_PUSH 256"):
        cli.cmd_card(types.SimpleNamespace(want=["HASH_INIT=1", "HASH_PUSH=1"], name="t"))


def test_card_want_a_verb_never_written(monkeypatch):
    import types
    _card_reply(monkeypatch, b"accesses 0\n")
    with pytest.raises(cli.Fail, match=r"wanted LOOKUP=1, got 0"):
        cli.cmd_card(types.SimpleNamespace(want=["LOOKUP=1"], name="t"))


def test_card_want_accesses(monkeypatch, capsys):
    import types
    _card_reply(monkeypatch, b"accesses 0\n")
    assert cli.cmd_card(types.SimpleNamespace(want=["accesses=0"], name="t")) == 0


def test_card_want_refuses_a_name_it_does_not_know(monkeypatch):
    import types
    _card_reply(monkeypatch, b"accesses 0\n")
    with pytest.raises(cli.Fail, match=r"--want HASH=1: not a verb CARD-ISA.md names"):
        cli.cmd_card(types.SimpleNamespace(want=["HASH=1"], name="t"))


def test_card_want_hex_in_any_case(monkeypatch):
    # `$ff=0` passed when $FF was written once: names were compared as text
    # (card on MAME, final review). A $xx names the opcode, any case, and a
    # named verb's opcode is the same count as its name.
    import types
    _card_reply(monkeypatch, b"accesses 3\nff 1\n15 2\n")
    with pytest.raises(cli.Fail, match=r"wanted \$ff=0, got 1"):
        cli.cmd_card(types.SimpleNamespace(want=["$ff=0"], name="t"))
    assert cli.cmd_card(types.SimpleNamespace(want=["$ff=1", "$FF=1", "$15=2", "HASH_PUSH=2"], name="t")) == 0


def test_card_want_malformed(monkeypatch):
    import types
    _card_reply(monkeypatch, b"accesses 3\n")
    for w in ("HASH_PUSH", "accesses=x", "$zz=1", "$100=1"):
        with pytest.raises(cli.Fail, match=r"--want "):
            cli.cmd_card(types.SimpleNamespace(want=[w], name="t"))
