"""a2gs scripts: one command a line, stopping at the first failure (script.py)."""
from pathlib import Path

from a2gs.script import run_script


class FakeRunner:
    """Stands in for the CLI: records each command; `fail` names the ones that fail."""

    def __init__(self, fail=()):
        self.ran = []
        self.fail = set(fail)

    def __call__(self, argv):
        self.ran.append(argv)
        if argv[0] in self.fail:
            return 1, f"{argv[0]} failed"
        return 0, ""


def _script(tmp_path: Path, text: str) -> Path:
    p = tmp_path / "t.a2gs"
    p.write_text(text)
    return p


def test_comments_and_out(tmp_path):
    out = tmp_path / "out"
    r = FakeRunner()
    rc = run_script(r, _script(tmp_path, "# a comment\n\nshot $OUT/x.png  # trailing\n"), out)
    assert rc == 0
    assert r.ran == [["shot", f"{out}/x.png"]]
    assert "shot" in (out / "transcript.txt").read_text()


def test_stops_at_first_failure(tmp_path, capsys):
    r = FakeRunner(fail={"peek"})
    rc = run_script(r, _script(tmp_path, "status\npeek 0\nshot x.png\n"), tmp_path / "out")
    assert rc == 1
    assert [a[0] for a in r.ran] == ["status", "peek"]
    assert "line 2" in capsys.readouterr().err
    assert "line 2" in (tmp_path / "out" / "transcript.txt").read_text()


def test_expect_fail(tmp_path):
    r = FakeRunner(fail={"text"})
    assert run_script(r, _script(tmp_path, "expect-fail text\n"), tmp_path / "a") == 0
    r = FakeRunner()
    assert run_script(r, _script(tmp_path, "expect-fail text\n"), tmp_path / "b") == 1


def test_quoted_arguments(tmp_path):
    r = FakeRunner()
    run_script(r, _script(tmp_path, 'wait-text "ROM Version" --timeout 20\n'), tmp_path / "out")
    assert r.ran == [["wait-text", "ROM Version", "--timeout", "20"]]
