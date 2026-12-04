"""a2gs scripts (`a2gs run SCRIPT`): one command a line.

Each line is shell-split; `#` starts a comment. A line is any a2gs command
(without `a2gs` and `--name`, which the script's session supplies), or:

    expect-peek ADDR HEX     the bytes at ADDR are HEX
    expect-fail COMMAND...   COMMAND must fail
    expect-shot-differs A B X Y W H FRACTION
                             at least FRACTION of the pixels in the
                             rectangle X Y W H of the 640 x 200 screen
                             differ between shots A and B
    sleep SECONDS            run that many emulated seconds

`$OUT` is the output directory. The script stops at the first failing line,
naming it, and leaves transcript.txt there: each line and what it gave.
"""
from __future__ import annotations

import shlex
import sys
from pathlib import Path
from typing import Callable

# A runner takes a command's words and gives (exit status, its output).
Runner = Callable[[list[str]], "tuple[int, str]"]


def parse_line(line: str, out_dir: Path) -> list[str]:
    words = shlex.split(line, comments=True)
    return [w.replace("$OUT", str(out_dir)) for w in words]


def shot_differs(a: str, b: str, x: str, y: str, w: str, h: str, fraction: str) -> tuple[int, str]:
    from PIL import Image, ImageChops

    from .mouse import shot_box
    with Image.open(a) as ia, Image.open(b) as ib:
        if ia.size != ib.size:
            return 1, f"{a} is {ia.size[0]} x {ia.size[1]}, {b} {ib.size[0]} x {ib.size[1]}"
        try:
            box = shot_box(ia.size, int(x), int(y), int(w), int(h))
        except ValueError as e:
            return 1, str(e)
        diff = ImageChops.difference(ia.convert("RGB").crop(box), ib.convert("RGB").crop(box)).convert("L")
    changed = diff.width * diff.height - diff.histogram()[0]
    got = changed / (diff.width * diff.height)
    where = f"({x}, {y}, {w} x {h})"
    if got < float(fraction):
        return 1, f"only {got:.1%} of {where} differs between {a} and {b}; wanted {float(fraction):.0%}"
    return 0, f"{got:.1%} of {where} differs"


def run_line(runner: Runner, words: list[str]) -> tuple[int, str]:
    if words[0] == "expect-shot-differs":
        if len(words) != 8:
            return 1, "expect-shot-differs wants A B X Y W H FRACTION"
        return shot_differs(*words[1:])
    if words[0] == "expect-fail":
        rc, text = run_line(runner, words[1:])
        if rc == 0:
            return 1, f"expected {' '.join(words[1:])} to fail; it succeeded\n{text}"
        return 0, f"failed, as expected: {text}"
    if words[0] == "expect-peek":
        addr, want = words[1], words[2].upper()
        rc, text = runner(["peek", addr, str(len(want) // 2)])
        if rc != 0:
            return rc, text
        got = text.strip().upper()
        if got != want:
            return 1, f"{addr} holds {got}, expected {want}"
        return 0, got
    return runner(words)


def run_script(runner: Runner, path: Path, out_dir: Path) -> int:
    out_dir.mkdir(parents=True, exist_ok=True)
    transcript = []
    status = 0
    for n, line in enumerate(Path(path).read_text().splitlines(), 1):
        words = parse_line(line, out_dir)
        if not words:
            continue
        rc, text = run_line(runner, words)
        transcript.append(f"{n}: {' '.join(shlex.quote(w) for w in words)}\n"
                          f"   {'ok' if rc == 0 else 'FAIL'}{': ' + text.strip() if text.strip() else ''}")
        if rc != 0:
            print(f"{path}: line {n} failed: {line.strip()}\n{text.strip()}", file=sys.stderr)
            transcript.append(f"stopped at line {n}")
            status = 1
            break
    (out_dir / "transcript.txt").write_text("\n".join(transcript) + "\n")
    return status
