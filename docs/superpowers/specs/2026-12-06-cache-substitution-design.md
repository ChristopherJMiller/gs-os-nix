# Substituting from a binary cache: `:b` on the IIgs, Ed25519 on the card

Status: design, 2026-12-06. The owner's answers in the brainstorm are marked
**(owner)**; everything else is a proposal of this document, marked
**(call)** where it is a choice a builder could revisit.

## Why

The REPL now runs on an emulated IIgs with the card, and every line's card work
is proven (2026-12-05-card-on-mame-design.md). The owner's next interest is the
network, because it gives the card more interesting work: a download has to be
trusted, and trust in Nix is signatures and hashes -- exactly the arithmetic the
65816 cannot afford and an FPGA does in microseconds.

The first networking feature is **substitution (owner)**: the IIgs evaluates a
derivation, computes its output path, and fetches that path from a binary cache
instead of building it, checking the cache's Ed25519 signature and the NAR's
SHA-256 itself.

## What success looks like

On the emulated IIgs, with the card:

```
nix> :b derivation { name = "a2nix-hello"; system = "x86_64-linux"; builder = "/bin/sh"; args = [ "-c" "echo hello from the cache > $out" ]; }
/nix/store/<hash>-a2nix-hello: 1 signature (a2nix-test-1), 128 bytes, sha256 ok -- 2.1 s
```

and the same line with no card answering the same, slower, with the card
counted at zero accesses. A host built and signed the same expression; the IIgs
computed the same output path on its own, found it in the cache, and proved the
bytes are the ones the host signed. Per line, the harness shows MAME's card work
equal to a2min's (`ED25519_VERIFY 1`, `HASH_INIT/PUSH/FINAL`), as the REPL
session does today.

## Goals

- `:b <expr>` in the REPL **(owner)**: force `<expr>` to a derivation, and for
  each of its outputs, substitute the output path from the configured cache.
  Print each path, what was checked, the byte count and the time.
- Plain HTTP to a cache **on the owner's own network (owner)**. The IIgs trusts
  nothing that box says: a path is accepted only with a valid Ed25519 signature
  from a trusted key over its narinfo fingerprint, and only if the NAR's
  SHA-256 and size match the signed values.
- The NAR is **kept as one file (owner)**, not unpacked: the store and its file
  system translator (L7's FST) are not part of this work.
- **`ED25519_VERIFY` on the card (owner)** as an engine running the whole
  check (below). **The engine is general (owner):** modular arithmetic for any
  odd modulus up to 4096 bits, so that X25519 (TLS's key exchange) and RSA-2048
  and RSA-4096 signature checks (cache.nixos.org's certificate chain) are later
  programs on the same hardware, with no second arithmetic unit.
- **With no card, the 65816 checks the signature itself (owner)**, in C, as
  SHA-256 has a C path today. The no-card session measures what the card buys.
- **Marinetti over an Uthernet (owner)**: on MAME the original Uthernet
  (CS8900A) over a TAP device; on a real IIgs an Uthernet II with Marinetti's
  driver.

## Non-goals

- TLS. **It is the next step, not this one (owner)**, and this work must not
  make it harder (the arithmetic engine is shared). cache.nixos.org itself is out of
  reach until then: it answers plain HTTP with `301` to HTTPS (measured
  2026-12-06).
- Compression. The LAN cache serves `Compression: none` **(call)**; a narinfo
  naming any other compression is `E_UNSUP`. Safe because the signature covers
  the fingerprint (`1;<path>;<narHash>;<narSize>;<refs>`), not the compressed
  file (measured on a cache.nixos.org narinfo, 2026-12-06: `Compression: zstd`,
  `FileHash` separate from the signed `NarHash`).
- Unpacking, references and closures: `:b` fetches the outputs named, not what
  they refer to. Reading files inside a fetched NAR, and substitution during
  evaluation (import-from-derivation), are later.
- Building. A path the cache does not have is an error, not a build.
- Uthernet II emulation (the W5100); a TCP/IP stack of our own; Ethernet on the
  card. Considered and not chosen **(owner)**.

## Anti-goals

- **Never accept a path without a valid signature from a trusted key.** No
  "skip the check" mode, no trust in the cache's word, no fallback that writes
  unverified bytes where the verified ones go. A failed check leaves no NAR
  behind.
- Accept **exactly** what Nix accepts: Nix verifies with libsodium's
  `crypto_sign_verify_detached`, and the VM and the card must agree with it on
  every input, including malformed ones (below).
- No secret in the repo: the signing key's secret half is generated at test
  time and discarded, never committed. The Apple ROM is supplied by the owner,
  never committed, with no URL to it (the owner's rule). Marinetti and its link
  layer are supplied the same way and never committed or fetched by a build
  (its license is unchecked) **(call: the existing reference link to its
  vendor's page in REFERENCES.md stays -- it is documentation, not a fetch)**.
- The owner's `LD_LIBRARY_PATH` never reaches MAME (as today).

## Approaches considered

**How the IIgs reaches a cache (owner chose the first):** a plain-HTTP cache on
the LAN now, TLS on the card later; TLS on the card now (X25519, AES-GCM,
RSA-2048 certificate checks against a pinned ISRG Root X1 -- cache.nixos.org is
TLS 1.3 with a Let's Encrypt RSA-2048 chain); a LAN cache for good, D9 as
written. The first gets a working, fully-verified path soonest and keeps TLS's
hardest shared piece -- curve arithmetic -- on the critical path.

**What the first version proves (owner chose the first):** evaluate, then
substitute; fetch a given store path with no evaluation; unpack into a real
`/nix/store` first (blocked on the FST).

**The network (owner chose the first):** Marinetti + Uthernet -- works in MAME
today and is the IIgs's standard stack; Uthernet II's hardware TCP driven
directly (needs a W5100 model in our MAME); Ethernet on the a2nix card (changes
hardware rev A, needs a TCP/IP stack on the card).

**Where it starts (owner chose the first):** `:b` in the REPL; substitution
inside evaluation (`readFile "${drv}/f"`); a separate GS/OS program.

**How the card does Ed25519 (owner chose the first):**

1. **A curve engine running the whole check.** Field arithmetic mod
   p = 2^255 - 19 and a small sequencer running a stored program of field
   steps; `ED25519_VERIFY` is one program, one verb, pass or fail. X25519 is a
   second program later. Rough guess 3-5k LUTs.
2. A field unit the 65816 drives step by step: smaller (~2-3k LUTs), but tens
   of thousands of card accesses a check -- the bus crossing that
   `checks.verb-economics` exists to refuse.
3. A small RISC-V core with the multiplier as its helper, Ed25519 and later TLS
   as firmware: most flexible, but the card becomes programmable -- a second
   toolchain and another layer to verify.

The first matches the verb CARD-ISA already reserves (`$70`), keeps the card's
one-verb-one-job shape, and reaches X25519 without making the card a computer.

**How general the engine is (owner chose the second):** arithmetic for
Ed25519's prime only, small and slow as D8 allows, with RSA decided at the TLS
step; or a general multi-precision modular multiplier, operands up to 4096 bits,
so TLS needs no second unit. The owner chose the general one knowing it is
bigger and harder to fit, and chose what gives first if it does not fit
(section 5).

## The design

### 1. The host side: a cache and a key

- A signing key made at test time with `nix key generate-secret --key-name
  a2nix-test-1`; its public half (`nix key convert-secret-to-public`) is what
  the IIgs trusts. The secret file lives in a scratch directory and is deleted
  after signing.
- The cache: the host builds the demo expression (`nix-build` on a file holding
  exactly the text the REPL line evaluates), signs the output (`nix store
  sign`), and copies it with `nix copy --to 'file://<dir>?compression=none'`.
  `<dir>` then holds `nix-cache-info`, `<hash>.narinfo` and `nar/<...>.nar`,
  all the host's own output (D7).
- Any plain HTTP server serves `<dir>` **(call: `python3 -m http.server`,
  bound to the TAP address only)**. A recipe (`just cache-serve`, name a call)
  does all of this.
- The demo derivation's builder must exist in the host's sandbox: `/bin/sh` is
  in NixOS's default `sandbox-paths` **(call; a builder may pick another)**.

### 2. Configuration on the IIgs

A file beside the VM, read when `:b` first runs **(call)**, in nix.conf's
syntax and with its two keys only:

```
substituters = http://10.0.2.1:8080
trusted-public-keys = a2nix-test-1:<base64 of 32 bytes>
```

One substituter, any number of keys. A malformed file, or `:b` with no file, is
an error naming the file. Name and location are the builder's call (the data
volume, `/A2NIX/`, is where `readFile` already reads in the emulator).

### 3. `:b`, step by step

1. The REPL sees a line starting `:b ` (today every line is Nix). The rest is
   compiled and run as a line is now; the value must be a derivation (an
   attribute set with `type = "derivation"`), else `E_TYPE`.
2. For each output in `outputs`, take its `outPath` (the VM computes it today,
   checked against the host in DERIVATION.md's fixtures) and its 32-character
   hash part.
3. `GET /<hashpart>.narinfo` over Marinetti (HTTP/1.0 or 1.1 with
   `Connection: close`, **builder's call**). A `404` is "not in the cache".
   Parse `StorePath`, `URL`, `Compression`, `NarHash`, `NarSize`, `References`,
   `Sig` (several `Sig` lines allowed). `StorePath` must equal the path asked
   for.
4. **Trust:** build the fingerprint
   `1;<StorePath>;<NarHash>;<NarSize>;<References as full paths, comma-separated>`
   exactly as Nix does (`ValidPathInfo::fingerprint`; check the host's Nix
   source for the exact form, e.g. whether `NarHash` is written `sha256:` +
   nixbase32). For each `Sig` whose key name is trusted, verify (section 4).
   None valid: fail, fetch nothing.
5. `GET /<URL>`. Stream the body: every buffer from Marinetti goes to the card's
   hash (`HASH_INIT`, then `HASH_PUSH` with 16-byte bursts -- ~11 cycles a
   byte, CARD-ISA "Measured economics") or, with no card, to `sha256.c`; and
   to a temporary file through GS/OS `Write`.
6. At the end: byte count = `NarSize` and digest = `NarHash`, else delete the
   temporary file and fail. On success rename it to its final name (the
   15-character ProDOS limit and the name's mapping from the hash part are the
   builder's call; nixbase32 is lower-case letters and digits, so one prefix
   letter makes it a legal ProDOS name).
7. Print one line per output (as in "What success looks like").

Errors are new codes in BYTECODE.md's table **(call: names)** -- one for "the
cache did not answer or does not have it", one for "no valid signature from a
trusted key", one for "the bytes do not match the signed hash or size" -- each
with a message naming the path. Compression other than `none` is `E_UNSUP`.

### 4. Ed25519: what "valid" means, and who computes what

**The rule is libsodium's `crypto_sign_verify_detached`**, which Nix calls. For
a public key A (32 bytes), a signature R || S (64 bytes) and a message M (the
fingerprint), it fails when: S is not canonical (S >= L, the group order, or
the top bits of byte 63 set); R has small order; A is not a canonical encoding,
has small order, or does not decode to a point. Otherwise it computes
k = SHA-512(R || A || M) mod L and accepts exactly when the encoding of
[S]B - [k]A equals R, byte for byte (cofactorless, compared as encodings). The
builder confirms each rule against the libsodium version the host's Nix links,
and each rule gets a fixture and a mutation.

**The split (call):** the 65816 parses, checks S's canonicity, computes
SHA-512(R || A || M) and reduces it mod L -- code the no-card path needs
anyway -- and hands A, R, S and k to the card. The card does the rest: decode A
(with its checks), the small-order checks, the double scalar multiplication,
the encoding and the comparison, and answers pass or fail. If SHA-512 on the
65816 turns out to dominate a `:b` with the card (measure it), a SHA-512 mode
for the card's hash unit is the follow-up, under verb-economics.

**With no card** the 65816 does all of it in C: a new segment in its own bank
(VM.md, D31), field arithmetic in 16-bit limbs. Its speed is measured and
written down, not promised; the brainstorm's rough guess was a minute or more
per signature.

### 5. The card: a modular-arithmetic engine and `ED25519_VERIFY` (`$70`)

- **Arithmetic (owner: general):** add, subtract and multiply modulo any odd
  modulus of up to 4096 bits -- Montgomery multiplication, word-serial on the
  ECP5's 18x18 DSP blocks (the 25F has 28) -- with operands in block RAM (a
  4096-bit number is 512 bytes; the 25F has 56 DP16KD of 2.25 KB). Exponents
  and inversions are programs. A fast reduction for 2^255 - 19 is allowed as a
  mode if measurement shows Ed25519 needs it; it must not make the general path
  special.
- **Sequencer:** runs programs of modular operations from a small ROM.
  `ED25519_VERIFY` is one program; X25519's Montgomery ladder and an RSA
  public-key operation (s^65537 mod n) are later ones, with TLS. The programs
  are data the builder generates from a readable source (and checks against
  the C version), not hand-assembled bits.
- **Generality is proven now, not promised:** plan 1 has no RSA verb (no
  caller pays for one until TLS: verb-economics), so an RTL-level test runs the
  engine's RSA program on RSA-2048 and RSA-4096 public keys and signatures from
  real public certificates (e.g. the Let's Encrypt chain cache.nixos.org
  serves), with the expected values from the host's own tools, and fails if the
  engine is quietly 255-bit only.
- **Speed:** a check well under D8's 100 ms (a rough count: ~3,500 255-bit
  multiplications at tens of microseconds each); measured and written in
  CARD-ISA.md.
- **The verb:** inputs A, R, S and k (32 bytes each) through the ports the
  existing verbs use (`P0`-`P3` / `DATA`, the builder's call by bus cost), one
  status: pass, or fail with the reason (bad S, small order, bad A, mismatch)
  so that the VM's errors and the fixtures can tell them apart. CARD-ISA.md
  moves `$70` from "Deferred (L7)" to a defined verb.
- **Budget:** the count that matters is the placed one (HW-8: the card is
  14,680 LUT4, 60% of the 25F, at 43 MHz; ARCHITECTURE.md's 11,213 is
  `-noabc9`), and HW-11 promises the rest to board logic (capture, the margin
  monitor, JTAG/UART readout, `mem_bridge`, the SDRAM controller). Both counts
  get a row; the engine's paths may be multi-cycle but must not lower the
  card's clock below HW-8's ~40 MHz target. **If the card no longer fits the
  25F with the board logic, LOOKUP and `keycam.v` are deleted first (owner)**
  -- ~1.4k LUT4, 1,024 flops, and the slowest path -- with CARD-ISA, the VM's
  CPU path (already there) and the gates updated; if it still does not fit,
  the question returns to the owner (the LFE5U-45F drop-in, HW-11, or a slower
  engine). Until the board logic is measured, the builder reports the placed
  total and the room left, and does not delete LOOKUP on a guess.
- **Economics:** `checks.verb-economics` gains `ED25519_VERIFY` against the
  C path; it passes by orders of magnitude or the design is wrong.
- a2min runs the Verilated RTL as today, so every a2min run checks the real
  engine; `A2MIN_VERB_MASK` can mask the new verb, like SHA-256's.

### 6. a2min: a network it can test

a2min gains Marinetti's calls (tool set 54 in its tool trap, beside the Memory
Manager's) **(call)**: the calls the VM makes, answered from a directory the
run names (`A2MIN_CACHE=<dir>`, name a call) as if an HTTP server were serving
it, with no socket at all, so the flake check stays inside the sandbox. A
missing file is a `404`. Settings to make it fail on purpose (no answer, a cut
connection, a corrupted byte) let fixtures pin each error.

Fixtures (D7: the host's output): a cache the host makes with a throwaway key
(1.); for each signature rule, a narinfo whose `Sig` or key is altered so that
exactly that rule fails, with the host's verdict from `nix store verify
--trusted-public-keys ...` (or `nix path-info --sigs` against a served copy)
as the expected answer; a NAR with one byte changed; a narinfo with the wrong
`NarSize`. `checks.fixture-purity` still holds: the generators call `nix`, and
altering bytes (adding L to S, swapping in a small-order encoding from a fixed
list) is arithmetic and data, not a crypto library.

Some rules cannot be isolated with a host-made signature: a small-order R
whose equation *holds* needs an S computed with the secret key, which would put
signing arithmetic in a generator. **(call)** Such a rule takes a published
vector whose verdict is libsodium's (e.g. the "Taming the many EdDSAs" set),
recorded with its source in SOURCES.md's style; a rule no constructible input
can isolate (a non-canonical A whose mutation no input kills) is recorded as
D14 allows, not faked.

GS/OS in a2min is read-only today; `:b` needs `Create`, `Write`, `Destroy`
and a rename there, on a scratch volume the run names, and MAME's ProDOS data
volume must be writable for the session.

`checks.verb-economics` extends to the `:b` line (the NAR's hash and the
signature check, each forced onto the CPU).

### 7. MAME: the real thing

- The machine as today plus an Uthernet in a free slot (the card stays in 4).
- **The card search must never touch the Uthernet's registers.** Today
  `card_find` runs on every line and reads `$C0n1` of every Your Card slot,
  writing to `$C0n1`/`$C0n8` when it reads `$A2`; on the CS8900A, offset 0-1
  is the receive/transmit data port, so a read can swallow a received byte
  and a write can feed the transmit buffer. **(call)** The VM finds the card
  once, before Marinetti starts, and keeps the slot for the session (with no
  card, it keeps "none" and never probes again). A no-card session with the
  Uthernet present is the test.
- Marinetti and its Uthernet link layer installed on the boot disk from a path
  the owner supplies, like the ROM; TCP/IP set to a static address on the TAP
  network.
- MAME's only host networking on Linux is TUN/TAP (`-listnetwork`, 0.289): a
  tap device the owner creates once with root (`/dev/net/tun` exists on the
  dev machine), given the host's address on a private subnet, the cache server
  bound to it. A recipe prints the one-time commands rather than running sudo.
- A session (`just a2gs-fetch`, name a call) boots, types the `:b` line, and
  checks the answer and the card's work per line against a2min's, with the
  card and with none, as `a2gs-repl` does now.
- **A spike opens plan 2 (owner: after plan 1):** before any of plan 2's VM
  code, prove Marinetti on MAME's Uthernet can fetch a file from the host over
  TAP, driven through the `a2gs` harness. It needs what only the owner can
  supply -- Marinetti, its link layer for the original Uthernet (CS8900A; D9
  and REFERENCES.md name only the Uthernet II one), and the TAP device made
  once with root under the name MAME 0.289 opens (`tap-mess-...`) -- so the
  owner gets an exact list (version, file format, the commands) at the start
  of plan 1 and gathers them while it is built. If the spike fails for a
  reason other than a missing piece, the network choice returns to the owner.

## Order: two plans

1. **Ed25519.** The C path on the 65816 (SHA-512, mod L, the curve, every
   libsodium rule) with host-signed fixtures and no network at all; then the
   general engine in RTL with its RSA-size test, `ED25519_VERIFY`, a2min,
   CARD-ISA, verb-economics, area (and LOOKUP's deletion only if the card no
   longer fits, section 5). Self-contained and testable without a network,
   and the riskiest new piece. **First (owner).**
2. **Fetching.** The spike (section 7); `:b`; the narinfo, trust and NAR stream; a2min's
   Marinetti and fixtures; the host cache recipe; the MAME session with and
   without the card.

## Decisions to record

- **D9 amended:** cache.nixos.org now redirects plain HTTP to HTTPS (measured
  2026-12-06), so "no TLS" means a cache on the owner's network; TLS on the
  card is the planned next step, its key exchange and RSA checks on the
  card's modular-arithmetic engine.
- **D35 (new):** substitution starts as `:b`, from a LAN cache over Marinetti,
  NARs kept whole and uncompressed, Ed25519 checked exactly as libsodium does,
  on a general modular-arithmetic engine (operands to 4096 bits, programs
  from a ROM) with a C path for no card; if the card outgrows the 25F, LOOKUP
  and keycam go first.

## Left to the builder

Names (the recipe, the env variable, the error codes, the config file); HTTP
version; the NAR file's name on ProDOS; the verb's port layout; the field
representation and multiplier shape; the microprogram format; whether k or the
whole 64-byte digest goes to the card; the cache server; the demo derivation's
exact text, as long as host and IIgs evaluate the same text.

## Constraints carried over

Commit to main; push once `nix flake check` passes. Long jobs one at a time,
in the background. `python3` only inside `nix develop`. The vm-change skill's
gates for every VM change (bank 0, c-lint, bench, scoreboard, mutation-vm,
verb-economics, flake). No change to existing verbs' RTL beyond what `$70`
needs.
