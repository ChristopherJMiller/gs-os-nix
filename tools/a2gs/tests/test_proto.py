"""The command channel between the a2gs tool and MAME's Lua side (proto.py)."""
import os
import threading
import time
from pathlib import Path

from a2gs.proto import Rsp, Session, decode_cmd, decode_rsp, encode_cmd


def test_cmd_round_trip():
    args = [b"E0C0C1", b"1", b"line\nbreak", b"{ a = 1; }", b"\xff\x00"]
    verb, got = decode_cmd(encode_cmd("peek", args))
    assert verb == "peek"
    assert got == args


def test_cmd_has_one_line_per_argument():
    raw = encode_cmd("post", [b"a\nb", b"c"])
    assert raw.count(b"\n") == 3            # the verb, then each argument hex-encoded


def test_rsp_ok():
    r = decode_rsp(b"ok 12.5\nA2")
    assert r == Rsp(ok=True, time=12.5, message="", payload=b"A2")


def test_rsp_err():
    r = decode_rsp(b"err 3.0 unknown verb frob\n")
    assert r.ok is False
    assert r.time == 3.0
    assert r.message == "unknown verb frob"
    assert r.payload == b""


def _responder(ctl: Path, stop: threading.Event):
    """Answers each cmd.NNNNNN with its own sequence number, as Lua would."""
    seen = set()
    while not stop.is_set():
        for f in ctl.glob("cmd.[0-9][0-9][0-9][0-9][0-9][0-9]"):
            seq = f.name.split(".")[1]
            if seq in seen:
                continue
            seen.add(seq)
            tmp = ctl / f"rsp.{seq}.tmp"
            tmp.write_bytes(b"ok 0.0\n" + seq.encode())
            os.rename(tmp, ctl / f"rsp.{seq}")
        time.sleep(0.005)


def test_seq_monotonic(tmp_path):
    (tmp_path / "ctl").mkdir()
    (tmp_path / "pid").write_text(str(os.getpid()))
    stop = threading.Event()
    t = threading.Thread(target=_responder, args=(tmp_path / "ctl", stop), daemon=True)
    t.start()
    try:
        a, b = Session(tmp_path), Session(tmp_path)
        got = [s.call("time").payload for s in (a, b, a, b)]
    finally:
        stop.set()
        t.join()
    assert got == [b"000001", b"000002", b"000003", b"000004"]
