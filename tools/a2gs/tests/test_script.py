"""a2gs scripts: one command a line, stopping at the first failure (script.py)."""
from pathlib import Path

from a2gs import script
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


def _shots(tmp_path, changed: bool):
    from PIL import Image, ImageDraw
    a = Image.new("RGB", (704, 462), (255, 255, 255))
    b = a.copy()
    if changed:
        # a menu under x 330-450, y 12-72 of the 640 x 200 screen: 40% of it
        ImageDraw.Draw(b).rectangle([32 + 330, 32 + 24, 32 + 450 - 1, 32 + 72 - 1], fill=(0, 0, 0))
    a.save(tmp_path / "a.png")
    b.save(tmp_path / "b.png")
    return [str(tmp_path / "a.png"), str(tmp_path / "b.png")]


def test_expect_shot_differs(tmp_path):
    words = ["expect-shot-differs", *_shots(tmp_path, True), "330", "12", "120", "60", "0.10"]
    rc, text = script.run_line(FakeRunner({"expect-shot-differs"}), words)   # script.py's own
    assert rc == 0, text


def test_expect_shot_differs_fails_on_the_same_picture(tmp_path):
    words = ["expect-shot-differs", *_shots(tmp_path, False), "330", "12", "120", "60", "0.10"]
    rc, text = script.run_line(FakeRunner({}), words)
    assert rc == 1 and "0.0%" in text


def test_expect_fail_of_a_script_check(tmp_path):
    """expect-fail runs script checks itself, not through the runner (which
    knows no expect-shot-differs, so would always "fail as expected")."""
    r = FakeRunner({"expect-shot-differs"})
    same = ["expect-shot-differs", *_shots(tmp_path, False), "330", "12", "120", "60", "0.10"]
    assert script.run_line(r, ["expect-fail", *same])[0] == 0
    changed = ["expect-shot-differs", *_shots(tmp_path, True), "330", "12", "120", "60", "0.10"]
    assert script.run_line(r, ["expect-fail", *changed])[0] == 1
