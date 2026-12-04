"""CLI refusals that need no machine (cli.py)."""
import json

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
