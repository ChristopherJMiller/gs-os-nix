# The card on MAME, line by line: design

A short design (a small change; approved by Chris, 2026-12-05).

## Why

`just a2gs-repl` shows that the REPL on the emulated IIgs answers every line
as the host does. It does not show that the VM handed the card its work: with
no card the VM does that work on the CPU, and the answers are the same. Chris
wants to see the design's efficacy on a whole machine: that the card is used,
and what it buys and what it costs, before the networking side, where the
card has more to do.

## Goals

- On MAME, each line's card work (the verbs written to `CMD`, by verb), and
  a failure unless it is exactly the work a2min sees for the same line: the
  same VM on the same input hands the card the same jobs. Raw access counts
  differ (the VM polls `STATUS` while the card works) and are shown, not
  compared.
- The session as a whole must have issued every verb its lines exercise.
- The same session again with no card: no access to the card's registers,
  each answer the one a2min gives with no card (the host's, or `E_NOMEM`
  where the line needs the card's heap), and each line's emulated time with
  and without the card side by side.
- Two lines where the difference shows: a hash of 4 KB, and lookups in a set
  on the card's heap.

## Non-goals

- No change to the VM or the card's RTL.
- `MARK`/`COMPACT` (the card's mature collector) runs when an 8 MB half
  fills; no REPL line comes near it. Said, not asserted.
- Not a flake check: Apple's ROM (D13), as `a2gs-proof` and `a2gs-repl`.

## Approaches

1. **All of it (chosen, Chris 2026-12-05):** counts asserted against a2min,
   the no-card rerun with times, the two new lines. `just a2gs-repl` runs two
   MAME sessions, about twice as long.
2. Proof only: the counts, no rerun, no new lines. Shows use, not value.
3. The counts in `a2gs-repl`, the comparison in a recipe of its own, run on
   demand.

## Measured on a2min first (2026-12-05, `--run-nix`, cycles)

| Line | Card | No card |
|---|---:|---:|
| `1 + 2 * 3` (`ALU64`) | 683,788 | 687,650 |
| `hashString "sha256" "abc"` | 779,750 | 1,446,136 |
| a derivation's `outPath` | 5,139,576 | 11,803,647 |
| `genList` of 3,000 | 31,747,319 | `E_NOMEM` |
| a hash of 4 KB (new) | 3,442,021 | 46,477,620 |
| 300 lookups in a 300-name set on the card's heap (new) | 77,315,190 (`LOOKUP` masked: 81,242,190) | `E_NOMEM` |
| the same lookups, the set still young (not in the session) | 55,789,282 | 47,693,235 |

The last row is the cost side: a line that fits in the nursery but collects
copies its survivors to the card over the slot bus, and runs slower than with
no card at all. EMULATOR.md records it with the rest.

A line with no card work still makes 8 accesses: the VM finding the card.

## The design

1. **a2min** counts each verb written to `CMD` and prints, after its run's
   summary, `verbs: HASH_INIT 1, HASH_PUSH 1, HASH_FINAL 1` (in order of
   first use), or `verbs: none`. Names from CARD-ISA.md's verb tables; a verb
   it has no name for prints as `$xx`.
2. **The harness** (`tools/a2gs/harness.lua`) counts the program's accesses
   to the watched slot and each verb written to its `CMD`, and its own peeks
   do not count. The watched slot is the card's, or slot 4 with `--no-card`,
   so that "the VM never touched it" is a count, not an inference. `load`
   zeroes the counts, as it clears "card used". `a2gs card` prints `card: N
   accesses; HASH_INIT 1, ...` (same names, same order rule as a2min), and
   `--want NAME=N` (repeatable; `accesses=N` too) fails naming the count
   that differs.
3. **Plan 1's proof scripts** pin the counter on a known program:
   `proof.a2gs` wants the hash's verbs, `proof-nocard.a2gs` wants
   `accesses=0`.
4. **`scripts/a2gs-repl.py`**: per line, the card's counts before and after;
   its verbs must equal a2min's for the line; the table gains the line's
   card work. The whole session's verbs must include the verbs the lines
   exercise (measured in the plan). Then a second session, `--no-card`:
   `accesses 0` at the end, each answer equal to a2min's with
   `A2MIN_NO_CARD=1` and, where that is not `E_NOMEM`, to the host's; a
   table of each line's MAME time with and without the card.
5. **Two lines** in `tests/a2gs/repl.txt`, the host's answers in
   `repl.exp`:
   - `builtins.hashString "sha256" (builtins.concatStringsSep "" (builtins.genList (x: "0123456789abcdef") 256))`
   - `let s = builtins.listToAttrs (builtins.genList (i: { name = "k${toString i}"; value = i; }) 300); in builtins.seq s (builtins.seq (builtins.length (builtins.genList toString 3000)) (builtins.foldl' (a: i: a + s.${"k${toString i}"}) 0 (builtins.genList (i: i) 300)))`

   (`listToAttrs` past ~500 names is `E_NOMEM` with the card too: long
   lists step 1, tasks 6-8, parked behind this work.)
6. **Docs**: EMULATOR.md "The card's work, line by line" (both sessions'
   tables, what the card buys and what it costs); RUNNING.md `a2gs card`;
   STATUS.md.

## Left to the builder

The wording of messages, the table's layout, and whether a2min's verb table
and the harness's are one file or two (a difference between them fails the
comparison, so drift cannot pass silently).

## Open, measured by the plan

The REPL keeps the card's heap from line to line; a2min starts each line
afresh. If a line's verbs on MAME differ from a2min's for that reason, the
difference is explained in the ledger and EMULATOR.md, not hidden.
