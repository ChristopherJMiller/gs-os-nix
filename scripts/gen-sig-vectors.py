#!/usr/bin/env python3
"""Ed25519 vectors, with the verdicts of libsodium as the host's Nix links it.

The rules the verdicts follow, and the formats, are docs/ED25519.md's. Two
kinds of ground truth (D7), as scripts/gen-vectors.py has:

  host       gen-sig-vectors.py [OUTDIR]
             A throwaway key (`nix key generate-secret`) signs store paths made
             by builtins.toFile, and an empty directory added by `nix store
             add`: `nix copy` puts them in a file:// cache with no compression
             and `nix store sign` signs them there; then the secret is deleted. The lines are those signatures as signed, each followed
             by a negative that changes one thing. A second throwaway key,
             generated until its A's sign bit (byte 31's top bit) is not the
             first's, signs three of the paths in a cache of its own, so that
             valid lines have A with either sign: lines key2-*.
             `nix store verify` judges every line, on a narinfo carrying that
             line's Sig and with that line's key trusted; the run fails if a
             verdict is not the one the line was built to have. Writes OUTDIR/host.vec and host.exp.

  published  gen-sig-vectors.py --published RFC8032.TXT CASES.JSON README.MD [OUTDIR]
             RFC 8032 section 7.1's TESTs 1, 2, 3 and 1024, and the twelve cases
             of ed25519-speccheck with LibSodium's verdicts read from its
             README's results table (docs/SOURCES.md: where each file comes
             from). Writes OUTDIR/published.vec and published.exp.

OUTDIR defaults to tests/sig. No crypto here: the message is the narinfo's
fingerprint, built by formatting its fields; the negatives are byte and
integer edits (S + L, an encoding from a fixed list); a failing line's reason
is the first of libsodium's byte rules it breaks, or a fact a published source
states. openssl ($OPENSSL, default `openssl`) only confirms that every valid
line's message and signature are the ones that were signed.

  .vec  <label> <A: 64 hex> <R||S: 128 hex> <message: hex, or - when empty>
  .exp  <label> ok | <label> fail <reason>
"""

from __future__ import annotations

import base64
import datetime
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

KEY_NAME = "a2nix-test-1"
KEY2_NAME = "a2nix-test-2"
# The paths the second key signs (indexes into the bases), and the negative
# after each, if any: b00 the shortest fingerprint, b03 and b04 SHA-512's
# boundary lengths.
KEY2_BASES = ((0, "msg-bit"), (3, "a-neg"), (4, None))
OPENSSL = os.environ.get("OPENSSL", "openssl")

# The group order and the field prime.
L = 2**252 + 27742317777372353535851937790883648493
P = 2**255 - 19

# ge25519_has_small_order's list, copied as data from libsodium 1.0.22
# (src/libsodium/crypto_core/ed25519/ref10/ed25519_ref10.c). The compare
# ignores the top bit of byte 31.
SMALL_ORDER = [bytes.fromhex(h) for h in (
    "0000000000000000000000000000000000000000000000000000000000000000",  # 0, order 4
    "0100000000000000000000000000000000000000000000000000000000000000",  # 1, order 1
    "26e8958fc2b227b045c3f489f2ef98f0d5dfac05d3c63339b13802886d53fc05",  # order 8
    "c7176a703d4dd84fba3c0b760d10670f2a2053fa2c39ccc64ec7fd7792ac037a",  # order 8
    "ecffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f",  # p - 1, order 2
    "edffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f",  # p, order 4
    "eeffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f",  # p + 1, order 1
)]

# Two encodings whose decoding libsodium's own test suite states
# (test/default/core_ed25519.c, libsodium 1.0.22):
#   y = 2: `p[0] = 2; assert(crypto_core_ed25519_add(p3, p2, p) == -1);` with
#     p2 a point that decodes -- y = 2 has no x (ge25519_frombytes fails).
#   max_canonical_p, y = p - 9: `crypto_core_ed25519_is_valid_point(...) == 1`
#     -- canonical, not small order, and it decodes.
Y2 = bytes.fromhex("02" + "00" * 31)
MAX_CANONICAL_P = bytes.fromhex("e4" + "ff" * 30 + "7f")

REASONS = ("s-noncanonical", "r-small-order", "a-noncanonical", "a-small-order",
           "a-invalid", "mismatch")


def le(b: bytes) -> int:
    return int.from_bytes(b, "little")


def enc(n: int) -> bytes:
    return n.to_bytes(32, "little")


def s_canonical(s: bytes) -> bool:
    """sc25519_is_canonical: S < L, as 32 little-endian bytes."""
    return le(s) < L


def small_order(e: bytes) -> bool:
    """ge25519_has_small_order: bytes 0-30 equal, byte 31 equal under 0x7f."""
    return any(e[:31] == x[:31] and (e[31] & 0x7F) == x[31] for x in SMALL_ORDER)


def a_canonical(a: bytes) -> bool:
    """ge25519_is_canonical: not (bytes 1-30 all ff, byte 31 & 7f = 7f, byte 0 >= ed)."""
    top = all(b == 0xFF for b in a[1:31]) and (a[31] & 0x7F) == 0x7F
    return not (top and a[0] >= 0xED)


def byte_rule(a: bytes, sig: bytes) -> str | None:
    """The first of libsodium's byte rules the line breaks, in open.c's order."""
    if not s_canonical(sig[32:]):
        return "s-noncanonical"
    if small_order(sig[:32]):
        return "r-small-order"
    if not a_canonical(a):
        return "a-noncanonical"
    if small_order(a):
        return "a-small-order"
    return None


def run(cmd: list[str], **kw) -> str:
    return subprocess.run(cmd, check=True, capture_output=True, text=True, **kw).stdout


def openssl_verifies(tmp: Path, a: bytes, sig: bytes, msg: bytes) -> bool:
    """The host's openssl on one Ed25519 signature (a raw DER public key).
    `dgst`, not `pkeyutl -rawin`: openssl 3.6.4's pkeyutl refuses an empty
    message ("Could not allocate 0 bytes"), RFC 8032's TEST 1."""
    (tmp / "o.der").write_bytes(bytes.fromhex("302a300506032b6570032100") + a)
    (tmp / "o.sig").write_bytes(sig)
    (tmp / "o.msg").write_bytes(msg)
    r = subprocess.run([OPENSSL, "dgst", "-verify", str(tmp / "o.der"), "-keyform", "DER",
                        "-signature", str(tmp / "o.sig"), str(tmp / "o.msg")],
                       capture_output=True, text=True)
    return r.returncode == 0 and r.stdout.strip() == "Verified OK"


def write_files(out: Path, stem: str, header: list[str],
                lines: list[tuple[str, bytes, bytes, bytes, str, str]]) -> None:
    """lines: (label, A, sig, msg, verdict 'ok'|'fail', reason or '')."""
    labels = [x[0] for x in lines]
    assert len(set(labels)) == len(labels), "labels must be unique"
    vec = [f"# {h}" if h else "#" for h in header]
    exp = []
    for label, a, sig, msg, verdict, reason in lines:
        assert re.fullmatch(r"[A-Za-z0-9.+_-]+", label), label
        assert len(a) == 32 and len(sig) == 64
        vec.append(f"{label} {a.hex()} {sig.hex()} {msg.hex() or '-'}")
        exp.append(f"{label} ok" if verdict == "ok" else f"{label} fail {reason}")
    out.mkdir(parents=True, exist_ok=True)
    (out / f"{stem}.vec").write_text("\n".join(vec) + "\n")
    (out / f"{stem}.exp").write_text("\n".join(exp) + "\n")


def summary(lines) -> str:
    counts: dict[str, int] = {}
    for x in lines:
        k = "ok" if x[4] == "ok" else x[5]
        counts[k] = counts.get(k, 0) + 1
    order = ("ok",) + REASONS
    return ", ".join(f"{k} {counts[k]}" for k in order if k in counts)


# --- host-made vectors -------------------------------------------------------

# Fingerprint lengths the bases must have. A fingerprint with no references is
# 108 bytes plus the name's length plus NarSize's digits. A regular file's NAR
# is at least 112 bytes, three digits, so a toFile path of a t - 111 byte name
# makes a t-byte fingerprint; an empty directory's NAR is 96 bytes, two
# digits, and with a one-byte name makes the shortest fingerprint there is,
# 111 bytes. SHA-512 hashes R || A || M, 64 + |M| bytes: 175, 176 and 192 put
# that at 239, 240 and 256 -- the length field just fitting the last block,
# spilling into a new one, and the data ending on a block.
SHORTEST = 111
TARGETS = (112, 128, 175, 176, 192)
REFS = (("a2nix-ref-1", "ref one"), ("a2nix-ref-2", "ref two"), ("a2nix-ref-3", "ref three"))


def narinfo_fields(text: str) -> dict[str, list[str]]:
    f: dict[str, list[str]] = {}
    for line in text.splitlines():
        k, _, v = line.partition(": ")
        f.setdefault(k, []).append(v)
    return f


def fingerprint(f: dict[str, list[str]]) -> str:
    """ValidPathInfo::fingerprint (Nix 2.34.9 src/libstore/path-info.cc), from
    the narinfo's own fields: references as full paths, sorted, comma-joined."""
    nar_hash = f["NarHash"][0]
    assert re.fullmatch(r"sha256:[0-9a-z]{52}", nar_hash), nar_hash
    refs = sorted("/nix/store/" + r for r in f["References"][0].split())
    return f"1;{f['StorePath'][0]};{nar_hash};{f['NarSize'][0]};{','.join(refs)}"


def negatives(base_a: bytes, base_sig: bytes):
    """Each negative changes one thing: (tag, A, sig, flip NarSize?, decodes)."""
    r, s = base_sig[:32], base_sig[32:]
    out = []

    def sig_r(r2):
        return r2 + s

    def sig_s(n):
        return r + enc(n)

    # Lines that reach the arithmetic first, so the boundary lengths get them.
    out.append(("msg-bit", base_a, base_sig, True, True))
    out.append(("s-L-1", base_a, sig_s(L - 1), False, True))
    out.append(("r-bit0", base_a, sig_r(bytes([r[0] ^ 1]) + r[1:]), False, True))
    out.append(("r-sign", base_a, sig_r(r[:31] + bytes([r[31] ^ 0x80])), False, True))
    out.append(("a-neg", base_a[:31] + bytes([base_a[31] ^ 0x80]), base_sig, False, True))
    out.append(("a-maxcanon", MAX_CANONICAL_P, base_sig, False, True))
    out.append(("a-y2", Y2, base_sig, False, False))
    out.append(("a-y2-sign", Y2[:31] + bytes([0x80]), base_sig, False, False))
    for t in range(2, 19):
        out.append((f"r-p+{t}", base_a, sig_r(enc(P + t)), False, True))
    # S: the bound and the top bits.
    out.append(("s+L", base_a, sig_s(le(s) + L), False, True))
    out.append(("s-L", base_a, sig_s(L), False, True))
    for bit in (0x20, 0x40, 0x80):
        out.append((f"s-top{bit:02x}", base_a, r + s[:31] + bytes([s[31] | bit]), False, True))
    # The small-order list as R and as A, with and without byte 31's top bit.
    for i, e in enumerate(SMALL_ORDER):
        for sign in (0, 0x80):
            e2 = e[:31] + bytes([e[31] | sign])
            tag = f"{i}{'-sign' if sign else ''}"
            out.append((f"r-small{tag}", base_a, sig_r(e2), False, True))
            out.append((f"a-small{tag}", e2, base_sig, False, True))
    # A not canonical: p + t, two of them libsodium's own test points.
    for t in (2, 8, 9, 18):
        out.append((f"a-p+{t}", enc(P + t), base_sig, False, True))
    out.append(("a-p+9-sign", enc(P + 9)[:31] + b"\xff", base_sig, False, True))
    return out


def gen_host(out: Path) -> int:
    nix_version = run(["nix", "--version"]).strip()
    nix_bin = os.path.realpath(shutil.which("nix") or "nix")
    closure = run(["nix-store", "-qR", nix_bin]).split()
    sodium = [p for p in closure if "-libsodium-" in p]
    if len(sodium) != 1:
        print(f"FATAL: expected one libsodium in nix's closure, found {sodium}", file=sys.stderr)
        return 1
    sodium_name = sodium[0].split("-", 1)[1]

    tmp = Path(tempfile.mkdtemp(prefix="a2nix-sig-"))
    try:
        return host_in(tmp, out, nix_version, sodium_name)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def new_key(sk: Path, name: str) -> tuple[str, bytes]:
    """A throwaway secret key at sk; its public key, and A."""
    sk.write_text(run(["nix", "key", "generate-secret", "--key-name", name]))
    sk.chmod(0o600)
    pk = run(["nix", "key", "convert-secret-to-public"], input=sk.read_text()).strip()
    a = base64.b64decode(pk.split(":", 1)[1])
    assert pk.startswith(name + ":") and len(a) == 32
    return pk, a


def host_in(tmp: Path, out: Path, nix_version: str, sodium_name: str) -> int:
    sk = tmp / "secret-key"
    pk, key_a = new_key(sk, KEY_NAME)
    # The second key: A's sign bit the other way from the first's (rule 5
    # negates x by it; one key alone tests one sign). Half of all keys do.
    sk2 = tmp / "secret-key-2"
    for _ in range(64):
        pk2, key2_a = new_key(sk2, KEY2_NAME)
        if key2_a[31] >> 7 != key_a[31] >> 7:
            break
    else:
        print("FATAL: 64 keys, every one's sign bit the first key's", file=sys.stderr)
        return 1

    # The bases, one per negative and one more to end on a valid line: the
    # empty directory, the boundary lengths, three small paths and one that
    # refers to all three, then more lengths.
    n_bases = len(negatives(key_a, bytes(64))) + 1
    fills = [t for t in range(113, 323, 3) if t not in TARGETS]
    fills = fills[: n_bases - 1 - len(TARGETS) - len(REFS) - 1]
    targets = [SHORTEST, *TARGETS, *[None] * (len(REFS) + 1), *fills]
    (tmp / "empty").mkdir()
    empty = run(["nix", "store", "add", "--name", "d", str(tmp / "empty")]).strip()

    def sized(t: int) -> str:
        return f'(builtins.toFile "{("a2nix-sig-" + "x" * t)[: t - 111]}" "a2nix sig {t}")'

    refs = " ".join(f'(builtins.toFile "{n}" "{c}")' for n, c in REFS)
    uses = " ".join(f"${{builtins.elemAt r {i}}}" for i in range(len(REFS)))
    expr = (f"let r = [ {refs} ]; in [ {' '.join(map(sized, TARGETS))} ] ++ r"
            f' ++ [ (builtins.toFile "a2nix-refs" "{uses}") {" ".join(map(sized, fills))} ]')
    paths = [empty, *json.loads(run(["nix", "eval", "--json", "--expr", expr]))]
    assert len(paths) == n_bases == len(targets), (len(paths), n_bases)

    cache = tmp / "cache"
    run(["nix", "copy", "--to", f"file://{cache}?compression=none", *paths])
    run(["nix", "store", "sign", "--store", f"file://{cache}", "--key-file", str(sk), *paths])
    sk.unlink()                                              # the secret is gone
    cache2 = tmp / "cache2"
    paths2 = [paths[i] for i, _ in KEY2_BASES]
    run(["nix", "copy", "--to", f"file://{cache2}?compression=none", *paths2])
    run(["nix", "store", "sign", "--store", f"file://{cache2}", "--key-file", str(sk2), *paths2])
    sk2.unlink()                                             # the second is gone too

    bases = []
    for path, target in zip(paths, targets):
        hashpart = path[len("/nix/store/"):][:32]
        text = (cache / f"{hashpart}.narinfo").read_text()
        f = narinfo_fields(text)
        sigs = f.get("Sig", [])
        assert len(sigs) == 1 and sigs[0].startswith(KEY_NAME + ":"), sigs
        sig = base64.b64decode(sigs[0].split(":", 1)[1])
        fp = fingerprint(f)
        if target is not None and len(fp) != target:
            print(f"FATAL: {path}: fingerprint is {len(fp)} bytes, wanted {target}", file=sys.stderr)
            return 1
        bases.append({"path": path, "hash": hashpart, "text": text, "sig": sig, "fp": fp,
                      "refs": len(f["References"][0].split())})
    if not any(b["refs"] >= 2 for b in bases):
        print("FATAL: no base with several references", file=sys.stderr)
        return 1

    def narinfo_for(b, sig: bytes, flip_size: bool, name: str = KEY_NAME) -> tuple[str, bytes]:
        """The base's narinfo with no CA line (a content-addressed path is
        trusted with no signature at all), this Sig, and NarSize's last digit
        with bit 0 flipped when asked: one bit of the fingerprint."""
        lines, msg = [], b["fp"].encode()
        for line in b["text"].splitlines():
            k, _, v = line.partition(": ")
            if k == "CA":
                continue
            if k == "Sig":
                line = f"Sig: {name}:{base64.b64encode(sig).decode()}"
            if k == "NarSize" and flip_size:
                v2 = v[:-1] + chr(ord(v[-1]) ^ 1)
                line = f"NarSize: {v2}"
                msg = b["fp"].replace(f";{v};", f";{v2};", 1).encode()
                assert sum(bin(x ^ y).count("1") for x, y in zip(msg, b["fp"].encode())) == 1
            lines.append(line)
        return "\n".join(lines) + "\n", msg

    def host_verdict(n: int, b, a: bytes, text: str, name: str = KEY_NAME) -> str:
        d = tmp / "verify" / f"{n:03d}"
        d.mkdir(parents=True)
        shutil.copy(cache / "nix-cache-info", d / "nix-cache-info")
        (d / f"{b['hash']}.narinfo").write_text(text)
        key = f"{name}:{base64.b64encode(a).decode()}"
        r = subprocess.run(["nix", "store", "verify", "--store", f"file://{d}", "--no-contents",
                            "--sigs-needed", "1", "--trusted-public-keys", key, b["path"]],
                           capture_output=True, text=True)
        if r.returncode == 0:
            return "ok"
        if r.returncode == 2 and "is untrusted" in r.stderr:
            return "fail"
        raise SystemExit(f"FATAL: nix store verify exited {r.returncode}: {r.stderr.strip()}")

    # The second key's signatures, from its own cache: the same paths, so the
    # same fingerprints.
    todo2 = []
    for i, tag in KEY2_BASES:
        b = bases[i]
        f = narinfo_fields((cache2 / f"{b['hash']}.narinfo").read_text())
        sigs = f.get("Sig", [])
        assert len(sigs) == 1 and sigs[0].startswith(KEY2_NAME + ":"), sigs
        sig2 = base64.b64decode(sigs[0].split(":", 1)[1])
        todo2.append((b, f"key2-b{i:02d}-ok-{len(b['fp'])}", key2_a, sig2, False, True, True))
        if tag:
            neg = {t[0]: t[1:] for t in negatives(key2_a, sig2)}[tag]
            todo2.append((b, f"key2-b{i:02d}-{tag}", *neg, False))

    lines = []                    # (label, A, sig, msg, verdict, reason)
    bad = 0
    todo_all = []
    for i, b in enumerate(bases):
        todo_all.append((b, f"b{i:02d}-ok-{len(b['fp'])}", key_a, b["sig"], False, True, True, KEY_NAME))
        if i < n_bases - 1:
            tag, a, sig, flip, decodes = negatives(key_a, b["sig"])[i]
            todo_all.append((b, f"b{i:02d}-{tag}", a, sig, flip, decodes, False, KEY_NAME))
    todo_all += [(*t, KEY2_NAME) for t in todo2]
    for b, label, a, sig, flip, decodes, as_signed, name in todo_all:
        text, msg = narinfo_for(b, sig, flip, name)
        rule = byte_rule(a, sig)
        if as_signed:
            want, reason = "ok", ""
            assert rule is None
        else:
            want = "fail"
            reason = rule or ("mismatch" if decodes else "a-invalid")
        got = host_verdict(len(lines), b, a, text, name)
        if got != want:
            print(f"DISAGREES {label}: built to be {want} {reason}, nix store verify says {got}",
                  file=sys.stderr)
            bad += 1
        if want == "ok" and not openssl_verifies(tmp, a, sig, msg):
            print(f"DISAGREES {label}: nix says ok, openssl rejects the message as built",
                  file=sys.stderr)
            bad += 1
        lines.append((label, a, sig, msg, want, reason))
    if bad:
        print(f"FATAL: {bad} line(s) where the host disagrees", file=sys.stderr)
        return 1

    lens = sorted({len(b['fp']) for b in bases})
    refs_label = next(f"b{i:02d}" for i, b in enumerate(bases) if b["refs"] >= 2)
    header = [
        "Ed25519 vectors made and judged by the host's own nix (docs/ED25519.md).",
        f"Made {datetime.date.today().isoformat()} by scripts/gen-sig-vectors.py ({nix_version},",
        f"{sodium_name} in its closure). Key {pk};",
        "its secret half was generated for this run and deleted after signing.",
        f"The key2-* lines: key {pk2},",
        f"generated until its A's sign bit (byte 31's top bit, here {key2_a[31] >> 7}) was not the",
        f"first key's ({key_a[31] >> 7}) -- rule 5 negates x by it -- and deleted after signing",
        f"b{KEY2_BASES[0][0]:02d}, b{KEY2_BASES[1][0]:02d} and b{KEY2_BASES[2][0]:02d}'s paths in a cache of its own.",
        "Each 'ok' line is a store path's fingerprint as signed; the line after it",
        "changes one thing. Every line's verdict is `nix store verify --no-contents",
        "--sigs-needed 1 --trusted-public-keys <A>` on a narinfo with that Sig (exit 0",
        "valid, 2 untrusted); a failing line's reason is the first rule it breaks.",
        f"Fingerprints of {lens[0]} to {lens[-1]} bytes. b00 is an empty directory named d,",
        "the shortest fingerprint there is (111: a 96-byte NAR); b01-b05 are 112, 128,",
        "175, 176 and 192 -- SHA-512 then hashes 176, 192, 239, 240 and 256 bytes",
        "(R || A || M; at 239 the length field just fits the last block, at 240 it",
        f"spills into a new one, at 256 the data ends on a block). {refs_label}'s path has",
        "three references.",
        f"Lines: {summary(lines)}.",
        "",
        "<label> <A> <R||S> <message>",
    ]
    write_files(out, "host", header, lines)
    print(f"wrote {out}/host.vec and host.exp: {len(lines)} lines ({summary(lines)}); "
          f"every verdict nix store verify's, every valid message openssl's")
    return 0


# --- published vectors -------------------------------------------------------

def rfc8032_tests(text: str) -> dict[str, tuple[bytes, bytes, bytes]]:
    """Section 7.1's TEST blocks: name -> (A, sig, message). Page breaks fall
    inside the long ones; only lines of bare hex are data."""
    # The headings, not their lines in the table of contents.
    start = re.search(r"^7\.1\.  Test Vectors for Ed25519$", text, re.M).end()
    sec = text[start: re.search(r"^7\.2\.  Test Vectors for Ed25519ctx$", text, re.M).start()]
    tests = {}
    for block in sec.split("-----TEST ")[1:]:
        name = block.splitlines()[0].strip()
        fields: dict[str, str] = {}
        want_len = None
        cur = None
        for line in block.splitlines()[1:]:
            s = line.strip()
            m = re.fullmatch(r"MESSAGE \(length (\d+) bytes?\):", s)
            if m:
                cur, want_len = "MESSAGE", int(m.group(1))
                fields[cur] = ""
            elif s.endswith(":") and s[:-1].isupper():
                cur = s[:-1]
                fields[cur] = ""
            elif cur and re.fullmatch(r"   [0-9a-f]+", line):
                fields[cur] += s
        a, sig, msg = (bytes.fromhex(fields[k]) for k in ("PUBLIC KEY", "SIGNATURE", "MESSAGE"))
        assert len(a) == 32 and len(sig) == 64 and len(msg) == want_len, (name, len(msg), want_len)
        tests[name] = (a, sig, msg)
    return tests


def libsodium_row(readme: str) -> list[str]:
    """The LibSodium row of the README's results table: 'V' or 'X' per case."""
    row = next(line for line in readme.splitlines() if line.startswith("|LibSodium"))
    cells = [c.strip() for c in row.strip().strip("|").split("|")[1:]]
    assert len(cells) == 12 and all(c in ("V", "X") for c in cells), cells
    return cells


# Cases whose A decodes and that LibSodium rejects with no byte rule broken:
# the README's condition table gives both A "mixed" (a point, of mixed order)
# and the cofactorless equation failing ("cof-less X").
SPECCHECK_EQUATION_FAILS = {4, 5}


def gen_published(rfc: Path, cases_p: Path, readme_p: Path, out: Path) -> int:
    tmp = Path(tempfile.mkdtemp(prefix="a2nix-sig-"))
    try:
        lines = []
        tests = rfc8032_tests(rfc.read_text())
        for name in ("1", "2", "3", "1024"):
            a, sig, msg = tests[name]
            assert byte_rule(a, sig) is None
            if not openssl_verifies(tmp, a, sig, msg):
                print(f"FATAL: RFC 8032 TEST {name} as read does not verify", file=sys.stderr)
                return 1
            lines.append((f"rfc8032-test{name}", a, sig, msg, "ok", ""))
        cases = json.loads(cases_p.read_text())
        verdicts = libsodium_row(readme_p.read_text())
        assert len(cases) == 12
        for i, c in enumerate(cases):
            a, sig, msg = (bytes.fromhex(c[k]) for k in ("pub_key", "signature", "message"))
            rule = byte_rule(a, sig)
            if verdicts[i] == "V":
                assert rule is None, (i, rule)
                lines.append((f"speccheck-{i}", a, sig, msg, "ok", ""))
            elif rule:
                lines.append((f"speccheck-{i}", a, sig, msg, "fail", rule))
            elif i in SPECCHECK_EQUATION_FAILS:
                lines.append((f"speccheck-{i}", a, sig, msg, "fail", "mismatch"))
            else:
                print(f"FATAL: speccheck case {i}: LibSodium rejects it and no rule "
                      "here says why", file=sys.stderr)
                return 1
    finally:
        shutil.rmtree(tmp, ignore_errors=True)

    header = [
        "Published Ed25519 vectors (docs/ED25519.md; sources in docs/SOURCES.md).",
        "rfc8032-test*: RFC 8032 section 7.1, TESTs 1, 2, 3 and 1024 (messages of",
        "0, 1, 2 and 1,023 bytes), all valid; each also verified by the host's openssl.",
        "speccheck-<i>: case <i> of cases.json, ed25519-speccheck (Chalkias, Garillot,",
        "Nikolaenko, \"Taming the many EdDSAs\", 2020), with LibSodium's verdict from",
        "the README's results table -- all twelve cases have one. A failing case's",
        "reason is the first byte rule it breaks; cases 4 and 5 break none, and the",
        "README's condition table says why they fail: A is a point (mixed order) and",
        "the cofactorless equation does not hold.",
        f"Lines: {summary(lines)}.",
        "",
        "<label> <A> <R||S> <message>",
    ]
    write_files(out, "published", header, lines)
    print(f"wrote {out}/published.vec and published.exp: {len(lines)} lines ({summary(lines)})")
    return 0


def main() -> int:
    args = sys.argv[1:]
    if args[:1] == ["--published"]:
        if len(args) not in (4, 5):
            print(__doc__, file=sys.stderr)
            return 2
        out = Path(args[4]) if len(args) == 5 else Path("tests/sig")
        return gen_published(Path(args[1]), Path(args[2]), Path(args[3]), out)
    if len(args) > 1 or (args and args[0].startswith("-")):
        print(__doc__, file=sys.stderr)
        return 2
    return gen_host(Path(args[0]) if args else Path("tests/sig"))


if __name__ == "__main__":
    sys.exit(main())
