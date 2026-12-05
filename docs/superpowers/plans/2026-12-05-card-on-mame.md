# The card on MAME, line by line: Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** `just a2gs-repl` proves, line by line, that the VM on the emulated IIgs hands the card the same work a2min sees, and shows what the card buys and costs against the same session with no card.

**Architecture:** a2min and the MAME harness both count the verbs written to the card's `CMD` register; the REPL driver diffs MAME's counts around each line, compares them with a2min's for that line, then runs the session again with `--no-card` for answers and times.

**Tech Stack:** C++ (sim/a2min.cpp), Lua (tools/a2gs/harness.lua, MAME 0.289's plugin API), Python (tools/a2gs, scripts/a2gs-repl.py), bash.

**Spec:** docs/superpowers/specs/2026-12-05-card-on-mame-design.md

## Global Constraints

- No change to `target/vm/` or `rtl/`.
- Apple's ROM is never in the repo, nor a URL to it; the MAME recipes skip (exit 77 / "SKIP") without it.
- The owner's LD_LIBRARY_PATH never reaches MAME (session.mame_env).
- `python3` exists only inside `nix develop`; the login shell is zsh (multi-flag loops go in bash scripts).
- Long jobs (MAME sessions, `nix flake check`) run one at a time, in the background.
- Answers in `tests/a2gs/repl.exp` are the host's (`--update`, D7).
- Verb names as CARD-ISA.md: `$10` HASH_INIT, `$11` HASH_STREAM, `$12` HASH_FINAL, `$15` HASH_PUSH, `$25` RESERVE, `$26` GEOMETRY, `$30` LOOKUP, `$40` MARK, `$41` COMPACT, `$50` ALU64; any other prints `$xx`.
- Counts print in order of first use, `NAME N` joined by `, `; none: `none`.

## Review Focus

1. A line whose card work depends on what earlier lines left on the card (the REPL keeps the heap; a2min starts afresh): the comparison must name the line and both counts, never pass by summing.
2. The harness's own `peek`/`poke` on the card's slot during a session (the self-test, `ports`): never counted.
3. A verb written while the card is busy, or a write to `CMD` the card refuses (`STATUS` ERR): counted as written; the comparison is of writes.
4. The no-card session on a disk whose battery RAM sets slot 4 to Your Card: impossible by construction (bram_fixture is None with `--no-card`), and `accesses 0` would catch it.
5. A line on MAME that times out or answers wrongly in the no-card session: a failure naming the line, not a hang (the driver's waits have timeouts).

---

### Task 1: a2min counts the card's verbs

**Files:**
- Modify: `sim/a2min.cpp` (card_write; the `--run-nbc`/`--run-nix` summary)
- Test: `scripts/a2min-gs.sh` (new case `verbs`)

**Interfaces:**
- Produces: after the line `a2min --run-nbc ...: N instructions, N CPU cycles, N slot accesses`, a line `verbs: NAME N, NAME N` or `verbs: none`.

- [ ] **Step 1: Write the failing case** `case_verbs` in `scripts/a2min-gs.sh`, added to `ALL`: `fixture eval-okay-hashstring-algos`, then `grep -qE '^verbs: .*HASH_INIT [0-9]+.*HASH_FINAL [0-9]+' "$WORK/out"`; the same fixture with `A2MIN_NO_CARD=1` wants `^verbs: none$`.
- [ ] **Step 2: Run it** `nix develop -c just build-a2min && nix develop -c bash scripts/a2min-gs.sh sim/build_a2min/a2min <nbc> target/build/cvm.omf target/gsapp verbs`. Expected: FAIL, no `verbs:` line.
- [ ] **Step 3: Implement** a 256-entry count array bumped in `card_write` when `off == R_CMD` (the verb as written, before `refuse_verb`'s substitution), a first-use order, the name table from Global Constraints, and the line printed after the summary.
- [ ] **Step 4: Run it**: Expected PASS; then all of `a2min-gs.sh` (13 cases + verbs) and `just a2min-gs` green.
- [ ] **Step 5: Commit** `sim/a2min.cpp scripts/a2min-gs.sh`.

### Task 2: the harness counts the card's work; `a2gs card`

**Files:**
- Modify: `tools/a2gs/harness.lua` (taps: counts; `verbs.card`; `load` zeroes), `tools/a2gs/a2gs/session.py` (the watched slot: the card's, or 4 with no card), `tools/a2gs/a2gs/cli.py` (`card`, `--want`), `tests/a2gs/proof.a2gs`, `tests/a2gs/proof-nocard.a2gs`, `docs/RUNNING.md`
- Test: `tools/a2gs/tests/test_cli.py`, `tools/a2gs/tests/test_session.py`

**Interfaces:**
- Produces: `a2gs card [--want NAME=N ...]` prints `card: N accesses; NAME N, ...` (or `; none`); exit 0, or 1 with `card: wanted NAME=N, got M`. The Lua verb `card` answers `accesses N` then one `XX N` line per verb (hex opcode, first-use order).
- Produces: session env `A2GS_WATCH_SLOT` (was `A2GS_CARD_SLOT`'s role for the taps) and `A2GS_CARD_SLOT` unchanged for "card used".

- [ ] **Step 1: Unit tests**: `test_card_names_the_verbs` (a fake post answering `accesses 4397\n15 256\n10 1\n12 1\n` prints `card: 4397 accesses; HASH_PUSH 256, HASH_INIT 1, HASH_FINAL 1`), `test_card_want_names_what_differs` (`--want HASH_PUSH=1` exits 1, says `wanted HASH_PUSH=1, got 256`), `test_card_want_accesses` (`--want accesses=0` against `accesses 0\n` exits 0), `test_mame_env_watches_slot_4_with_no_card` (mame_env with card_slot None has `A2GS_WATCH_SLOT=4`, no `A2GS_CARD_SLOT`).
- [ ] **Step 2: Run** `nix develop -c pytest tools/a2gs/tests -q`. Expected: the four FAIL (no `card` command; no watch slot).
- [ ] **Step 3: Implement** cli `card` (posting the Lua verb, names from the table), session env, and harness.lua: taps on `A2GS_WATCH_SLOT`'s `$C0n0-$C0nF` in banks 00/01/E0/E1 count accesses unless `harness_access`; a write to offset 0 counts the verb; `card_used` stays tied to `A2GS_CARD_SLOT`.
- [ ] **Step 4: Run** the unit tests: Expected PASS, harness suite green.
- [ ] **Step 5: Live test, RED then GREEN**: add `card --want HASH_INIT=1 --want HASH_FINAL=1` after the hash in `proof.a2gs` (the counts are proof.c's: one `HASH_INIT`, one `HASH_PUSH`, one `HASH_FINAL`; add `--want HASH_PUSH=1` once Step 6 shows it), and `card --want accesses=0` before `bye` in `proof-nocard.a2gs`. With the old harness.lua (git stash of the Lua only) `just a2gs-proof` fails "unknown verb card"; with the new, passes.
- [ ] **Step 6: Run** `just a2gs-proof` and `just a2gs-selftest`. Expected: both OK.
- [ ] **Step 7: Commit** with RUNNING.md's table row for `card`.

### Task 3: the REPL session proves the card's work and shows what it buys

**Files:**
- Modify: `scripts/a2gs-repl.py`, `tests/a2gs/repl.txt`, `tests/a2gs/repl.exp`, `docs/EMULATOR.md`, `docs/RUNNING.md`, `docs/STATUS.md`

**Interfaces:**
- Consumes: a2min's `verbs:` line (Task 1); `a2gs card` (Task 2).
- Produces: `just a2gs-repl` prints `A2GS-REPL OK: 17 lines typed on the emulated IIgs, every answer the host's, the card's work a2min's line by line; with no card N lines the host's, M E_NOMEM (the card's heap)`.

- [ ] **Step 1: The two lines** of the spec's design item 5 at the end of `repl.txt`; `python3 scripts/a2gs-repl.py --update` (the host's answers: the hash, `44850`). Commit nothing yet.
- [ ] **Step 2: The check, written first**: in `check`, per line `card` before and after (after the answer's wait, so the time is unchanged), the difference's verbs against `a2min_line`'s (extended to return its `verbs:` line); a mismatch is `bad = "line N: MAME's card work X, a2min's Y"`. The session's verbs must include `HASH_INIT, HASH_PUSH, HASH_FINAL, ALU64, LOOKUP` and whatever Step 3's run shows the lines exercise.
- [ ] **Step 3: Run** `just a2gs-repl` against Task 2's harness but with the per-line read disabled (a planted `continue`): Expected FAIL naming the first line with card work. Remove the plant: Expected the per-line comparison passes, or a difference to explain (Review Focus 1; rule in the ledger, EMULATOR.md says why).
- [ ] **Step 4: The no-card session**: after Ctrl-D and the Program Launcher, `a2gs stop`, `start --no-card` on the same disks, the same lines; each answer must equal `a2min_line` with `A2MIN_NO_CARD=1`, and equal the host's unless `error: E_NOMEM`; `card --want accesses=0` at the end; the table of MAME seconds with the card and without. Plant: start the second session with the card: Expected FAIL "accesses". Remove: PASS.
- [ ] **Step 5: Run** `just a2gs-repl` and `just a2gs-repl-boot`. Expected: both OK; record both tables.
- [ ] **Step 6: Docs** EMULATOR.md "The card's work, line by line" (both tables, the buy and the cost, the young-set measurement from the spec), RUNNING.md, STATUS.md.
- [ ] **Step 7: Commit**, then `nix flake check -L --max-jobs 2` in the background, push main.
