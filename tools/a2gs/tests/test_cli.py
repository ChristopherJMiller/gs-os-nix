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
