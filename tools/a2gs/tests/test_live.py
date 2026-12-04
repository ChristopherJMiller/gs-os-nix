"""The harness against a running machine: MAME dying, a wait that never ends,
two sessions with one name. Skipped unless A2GS_LIVE=1, which the recipes that
have the ROM set (`just a2gs-selftest`); they also supply A2GS_MAME, A2GS_ROMPATH,
A2GS_LUA and A2GS_DISK, as `bin/a2gs` does."""
import os
import signal
import subprocess
import sys
import time

import pytest

from a2gs.proto import MachineDead, Session
from a2gs import session as sess

pytestmark = pytest.mark.skipif(os.environ.get("A2GS_LIVE") != "1",
                                reason="needs the ROM and MAME: A2GS_LIVE=1")


def a2gs(*args, timeout=120):
    return subprocess.run([sys.executable, "-m", "a2gs", *args], capture_output=True,
                          text=True, timeout=timeout)


@pytest.fixture
def root(tmp_path, monkeypatch):
    monkeypatch.setenv("A2GS_ROOT", str(tmp_path / "root"))
    yield tmp_path / "root"
    for d in (tmp_path / "root").glob("*"):
        sess.stop(d.name)


def test_dead_machine(root):
    assert a2gs("start", "--name", "dead", "--no-card").returncode == 0
    s = Session(root / "dead")
    os.kill(s.pid(), signal.SIGKILL)
    t0 = time.monotonic()
    with pytest.raises(MachineDead) as e:
        s.call("screen")
    assert time.monotonic() - t0 < 5
    assert "harness ready" in str(e.value)          # the log's tail came with it
    r = a2gs("text", "--name", "dead")
    assert r.returncode != 0 and "not running" in r.stderr


def test_wall_cap(root):
    assert a2gs("start", "--name", "cap", "--no-card").returncode == 0
    t0 = time.monotonic()
    r = a2gs("wait-text", "NEVER", "--timeout", "1000", "--wall-cap", "5", "--name", "cap")
    assert r.returncode != 0
    assert time.monotonic() - t0 < 10
    assert "wall" in r.stderr


def test_session_names(root):
    assert a2gs("start", "--name", "x", "--no-card").returncode == 0
    pid = Session(root / "x").pid()
    r = a2gs("start", "--name", "x", "--no-card")
    assert r.returncode != 0 and f"pid {pid}" in r.stderr
    os.kill(pid, signal.SIGKILL)
    time.sleep(0.5)
    r = a2gs("start", "--name", "x", "--no-card")
    assert r.returncode == 0, r.stderr
    assert Session(root / "x").pid() != pid
