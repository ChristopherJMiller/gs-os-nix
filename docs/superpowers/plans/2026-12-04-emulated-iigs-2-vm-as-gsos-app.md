# The emulated IIgs, plan 2: the VM as a GS/OS application, and the REPL in MAME -- Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** One VM load file, `target/build/cvm.omf`, that GS/OS launches on the emulated IIgs and a2min runs the same way, every gate green, ending in `just a2gs-repl`: Nix lines typed on MAME answered on its screen as the host answers them.

**Architecture:** The VM stops assuming fixed banks. Its harness block moves from page 3 into its own globals; its regions and its C stack come from the Memory Manager at start-up; the bank tags in young and window pointers are read from globals; the card is found through `$C02D` and reached by long addresses. a2min gains orcarun's Memory Manager and Loader (shared headers), a Tool Locator, GS/OS's launch conventions and a tripwire on memory nobody owns, and runs the OMF file. On MAME the release's boot disk launches the VM from a second, fresh volume.

**Tech Stack:** ORCA/C (small memory model) and the ORCA linker; C++ (`sim/`: a2min, orcarun, shared headers); Python (`scripts/`, `tools/a2gs`); Nix (flake, `mkA2gsDisk`); MAME 0.289.

**Spec:** `docs/superpowers/specs/2026-12-03-emulated-iigs-design.md`, sections 4 and 5, Order steps 4 and 5. Plan 1 (done): `docs/superpowers/plans/2026-12-03-emulated-iigs-1-machine-harness.md`; its measurements: `docs/EMULATOR.md` "For plan 2".

## Calls this plan makes (the spec leaves them to the builder)

Measured or argued here so no task has to; each goes into DECISIONS.md as D34 (Task 7).

1. **Regions by `NewHandle` at start (the spec's approach 2), not Loader-placed segments.** Approach 1's promise -- "the code keeps compare-with-constant forms" -- fails for the tags: ORCA/C computes `(uint32_t)nursery >> 16` with a run-time call to `~LSHR4` (~300 cycles), measured 2026-12-04 on a three-line file. So the tags are globals under either approach. And a segment the Loader cannot place stops the launch with GS/OS's "system error $0201" (plan 1, Task 5), where the spec asks for "a clean message on the console". With a global, `IS_YOUNG` is `LDA abs` instead of `LDA #`: +2 cycles a test.
2. **The harness block** is a 256-byte global in `main.c` with page 3's layout, so every offset a2min and the docs know is kept. It is found by the signature `A2NIXHB1` at offset `$E0`. Its static defaults are what the machine without a2min needs (the REPL, GS/OS's file calls on). a2min writes every flag before each run.
3. **a2min's hook is `WDM $A2`.** On a 65816 it is a two-byte no-op, so on the IIgs it does nothing. a2min stops there once the VM has its regions, puts the `.nbc` image or the source into them, and resumes.
4. **The card is found through `$C02D`**: the slot register the ROM sets from the battery RAM's "Your Card" slots, a harmless soft-switch read. Only those slots' ID registers are read, 7 down to 1. The card is reached at `$E0C0nX` (long addressing).
5. **The C stack is the largest page-aligned bank-0 block up to 20 KB (`STACK_WANT`), at least 8 KB (`STACK_LEAST`).** The deepest path between two checks is 2,538 bytes, and plan 1 measured 33,024 bytes free in bank 0. Page alignment keeps today's `$xxFF` stack top, so the D register's low byte, and with it bench's cycle counts, stay as they are.
6. **a2min launches a program as GS/OS does**, with the data bank register at `$00`, which is never the program's own bank. A program that sets its own (`PHK`/`PLB`) passes; one that relies on GS/OS leaving it set fails at once. A program that returns from its entry instead of calling `QuitGS` is refused.
7. **a2min's tripwire becomes ownership.** A write is allowed only to the loaded program, a block the Memory Manager granted, or page 1. That covers the old floor checks and catches a region used before it is asked for.
8. **On MAME the VM boots from a second disk.** The release's `System.Disk` keeps everything but `Start`, which becomes a launcher. The launcher `QuitGS`es to `/A2NIX/CVM` on a fresh 800 KB volume in `flop4`. Plan 1 measured cadius writing the VM's 520 blocks whole on an empty volume and short on a trimmed one.

## Global Constraints

- MAME 0.289; Apple's ROM only by `requireFile`, never in the repository or by URL (D13). Recipes that need it exit 77 without it.
- **No second VM binary** (spec anti-goal): from Task 7 on, a2min and MAME run the same `cvm.omf`. `omf2bin` stays for flat images (a2min's self-test, M2), not for the VM.
- **Speed (D29; spec):** "the change to variable or relocated region addresses should cost at most **0.5% of `just bench`'s total**, each benchmark explained. Past that, the builder stops and brings the measurement to the owner before committing." This plan applies the limit to Tasks 3-5 together. The card's long addressing (Task 5) is expected to cost "one cycle per card access" and is recorded on its own.
- The nursery's bank is in every young pointer (`$80bbxxxx`): one whole bank, bank-aligned, i.e. a 64 KB `NewHandle` that may not cross a bank. The same holds for every region the code addresses as a whole bank.
- The machine defaults to 8 MB.
- Under GS/OS interrupts are on: the card's IRQ is never enabled, nothing in an interrupt touches the card, and the C stack's margin (`STACK_MARGIN`, 1 KB) covers what an interrupt pushes.
- **"Nothing is written to page 3 under GS/OS."**
- D7: every expected answer is the host's (`nix-instantiate --eval --strict`), never a model's.
- No change to the card's RTL (hardware plan 2).
- **Every VM change follows the vm-change skill**: the host's answer first, fixtures in every mode, a mutation per rule (`scripts/mutation-vm.sh` patterns dry-checked; a pattern on a line this plan changes is updated in the same task), the gates in order, and long jobs one at a time in the background.
- Work on main, one commit per task (attribution lines as the session gives them); `nix flake check` passes before main is pushed.

**The VM gates** (a task that changes the VM or a2min runs them all; the vm-change skill gives the order):
`just fixtures`, then `scripts/scoreboard.py --corpus tests/fixtures` in each stress mode (`--gc-stress`, `A2MIN_GC_PERIOD=2` and `=3`, `A2MIN_RESERVE_STRESS=1`, `A2MIN_RSET_LIMIT=1`, `A2MIN_VERB_MASK=4`, `A2MIN_NO_CARD=1`), `just fixtures-mature`, `just scoreboard`, `just bank-gate`, `just c-lint`, `just bench`, `just stack-stress`, `just repl-session`, `just verb-economics`, `just a2min-gs` (from Task 1), and `just mutation-vm` in the background. Expected: all pass, with the scoreboard at its ratchet and bench as the task says.

## Review Focus

1. **Interrupts on the IIgs while the VM talks to the card or runs deep.** a2min models no interrupts; GS/OS takes VBL and ADB interrupts throughout. A reasonable person expects the same answers on MAME as on a2min, with no corruption. Pinned by Task 10: the MAME session includes a line that promotes thousands of objects to the card and a recursion 200 deep.
2. **A machine with less memory than the VM needs.** The VM must say how much it needs and quit; no crash, no GS/OS system error. Pinned by Task 3's `nomem` case (a2min with 4 banks).
3. **Typing at `.CONSOLE`**: Delete, a line longer than the 80-column screen, and Ctrl-D to leave. Expected: Delete erases, long lines evaluate, Ctrl-D quits to GS/OS cleanly. Pinned by Task 8's console session (a2min) and Task 10's long line and Ctrl-D (MAME).
4. **Other "Your Card" slots, or no card at all.** MAME's default battery RAM sets slot 7 too. Expected: the VM reads only Your Card slots, finds the card in 4, and with no card answers on the CPU. Pinned by Task 5's `slots` case and Task 9's `--no-card` boot.
5. **A program whose data bank register is not its own.** GS/OS does not promise one. Expected: the VM sets it before touching a global. Pinned by Task 6 (a2min enters with `DBR = $00`) and Task 7 (every gate then runs that way).

---

## File map

| File | Role | Tasks |
|---|---|---|
| `target/vm/c/vm.h` | harness offsets `HB_AT`, region and tag globals, stack globals | 1, 3, 4 |
| `target/vm/c/main.c` | `struct harness hb`; `vm_entry`: regions, stack, `PHK`/`PLB`, quit | 1, 3, 4, 7 |
| `target/vm/c/memory.c` (new, `segment "core"`) | `regions_init`, `stack_init`, `say`, `vm_quit` | 3, 4, 8 |
| `target/vm/c/card.c` | long addressing; `card_find` by `$C02D` | 5 |
| `target/vm/c/repl.c` | standard I/O or `.CONSOLE`, echo, Delete, Ctrl-D, banner | 8 |
| `sim/gsos_mem.h`, `sim/omf_load.h` (new) | the Memory Manager and the Loader, out of orcarun | 2, 6 |
| `sim/a2min.cpp`, `sim/cpu65816.h` | `hb_base`, Tool Locator, ownership, `WDM`, I/O banks, `$C02D`, `--run-app`, `.CONSOLE` | 1-8 |
| `target/gsapp/mmtest.c`, `mmfault.c` (new) | a2min's GS/OS-world test programs | 2, 6 |
| `scripts/a2min-gs.sh` (new), `just a2min-gs`, `checks.a2min-gs` | a2min's GS/OS-world cases | 1-8 |
| `target/a2gs/launch.c`, `nix/lib/mkA2gsVolume.nix` (new) | `Start` that launches the VM; the fresh `/A2NIX` volume | 9 |
| `scripts/a2gs-repl.py`, `tests/a2gs/repl.txt`, `.exp`, `tests/a2gs/data/` (new) | the finish line | 10 |

---

### Task 1: The harness block: page 3 into memory the VM owns

**Files:**
- Modify: `target/vm/c/vm.h:30-95` (every `*_ADDR` and `STAT`), `target/vm/c/main.c` (the block), each `.c` that names a `*_ADDR` (unchanged spelling)
- Modify: `sim/a2min.cpp` (`RESULT`, `DIAG`, `STATS`, `0x0330`... by `hb_base`; the tripwire)
- Create: `scripts/a2min-gs.sh`; justfile recipe `a2min-gs`; flake check `a2min-gs`
- Modify: `scripts/mutation-vm.sh`, `docs/VM.md` (memory map), `docs/BYTECODE.md` (the harness contract)

**Interfaces:**
- Produces, `main.c`: `struct harness { uint8_t io[0xE0]; char sig[8]; uint8_t rest[0x18]; } hb;`, initialised with `sig` = `"A2NIXHB1"`, `io[0x34]` (GS/OS's file calls) = 1, `io[0x36]` (front mode) = `FRONT_REPL`, `io[0x37]` (the VM prints its answers, as `a2min --repl` sets it) = 1, the rest 0.
- Produces, `vm.h`: `#define HB_AT(off) ((uint32_t)&hb + (off))`. Every former address becomes `HB_AT(old - 0x300)`: `RESULT_ADDR` `HB_AT(0x00)`, `DIAG_ADDR` `0x10`, `RESULT_STAT_ADDR` `0x20`, `RESULT_ERR_ADDR` `0x21`, flags `0x30`-`0x38`, `STATS_ADDR` `0x40`. Reserved: `HB_REGION` `0x70` (8 x u32, Task 3), `HB_STACK_LO` `0x90` and `HB_STACK_HI` `0x92` (u16, Task 4), the signature at `0xE0`.
- Produces, a2min: `uint32_t hb_base`. It is found once per run by scanning the loaded program for the signature: exactly one match, the block at the match minus `$E0`. Every page-3 constant becomes `hb_base + off`, and a2min writes every flag `$30`-`$38` before the run.

- [ ] **Step 1: The failing test.** a2min's tripwire treats all of `$0300`-`$03FF` as nobody's, with its own message: `error: a write to $%04X, page 3, which no VM run touches`. `scripts/a2min-gs.sh` gets its first case, `page3`: `eval-okay-int-compare` runs under `a2min --run-nbc`, and the case passes only if the answer is the `.exp`'s and a2min exits 0.
- [ ] **Step 2: Watch it fail.** Run: `nix develop -c just a2min-gs page3`. Expected: FAIL, `a write to $0300, page 3`.
- [ ] **Step 3: Move the block** as the Interfaces say; a2min reads and writes through `hb_base` and finds the block by its signature (refusing none or two). Docs: VM.md's map gives page 3 as unused, the block as a global; BYTECODE.md's contract gives offsets.
- [ ] **Step 4: Watch it pass.** `nix develop -c just a2min-gs page3`: PASS. Then the VM gates. `just bench`: a global's absolute access replaces a constant long one, so expect equal or fewer cycles; record any change with `just bench-update` and the reason in the commit.
- [ ] **Step 5: Commit** "emulated IIgs 2, 1/10: the harness block is the VM's own -- page 3 untouched, found by its signature".

### Task 2: a2min's Memory Manager, shared with orcarun, and ownership

**Files:**
- Create: `sim/gsos_mem.h` (orcarun's `MemMgr`, `sim/orcarun.cpp:156-291`, over a RAM pointer and size it is given)
- Modify: `sim/orcarun.cpp` (uses it), `sim/a2min.cpp`
- Create: `target/gsapp/mmtest.c`, `target/gsapp/mmfault.c`; justfile recipe `gsapp` (built with `orcabuild -O`, flat for now)
- Test: `scripts/a2min-gs.sh` cases `mm`, `mm-fault`

**Interfaces:**
- Consumes: Task 1's `scripts/a2min-gs.sh`.
- Produces, a2min:
  - 16 MB of RAM.
  - The Memory Manager's pool is bank 0 `$0800`-`$BFFF` (less the image and the entry stack) and banks `$02`-`$7F`. Bank 1 is kept out, as on the IIgs. `A2MIN_RAM_BANKS=n` ends the pool at bank `n + 1`.
  - The Tool Locator at `$E10000` for the Memory Manager calls the VM and tests use: `MMStartUp` `$0202`, `NewHandle` `$0902`, `DisposeHandle` `$1002`, `FreeMem` `$1B02`, `MaxBlock` `$1C02`, `TotalMem` `$1D02`. Each has the toolbox's stack frame and errors; an unknown call aborts naming it.
  - GS/OS's trap at `$E100B0` is always on for `GetStdRefNum` `$2037`, `Read`/`Write` on the standard refs, and `Quit` `$2029`, which ends the run, exit 0. File calls still need `A2MIN_MOUNT`.
- Produces, the ownership tripwire, armed by `A2MIN_OWN=1` until Task 3 arms it for good:
  - A page map over 16 MB. Owned: the loaded image, page 1, the entry stack, and every block granted and not disposed.
  - A write elsewhere ends the run: `error: a write to $%06X, which no one owns, at pc $%06X`, exit 3.

- [ ] **Step 1: The failing tests.**
  - `mmtest.c` (`#pragma noroot`, its own entry: `PHK`/`PLB`, then `MMStartUp`, as the VM will do) writes these lines to standard output, then `QuitGS`:
    - `mm: user id ok` (non-zero);
    - `mm: bank at $XX0000` (a 64 KB `NewHandle`, `attrNoCross|attrNoSpec`, first and last byte written and read back);
    - `mm: bank 0 largest N` (a binary search, as `probe.c`'s);
    - `mm: done`.
  - `mmfault.c` disposes a block, then writes into it.
  - Case `mm` expects those four lines, with `XX` not `00` or `01`. Case `mm-fault` (with `A2MIN_OWN=1`) expects `which no one owns` and exit 3.
- [ ] **Step 2: Watch them fail.** `nix develop -c just a2min-gs mm mm-fault`. Expected: FAIL; a2min aborts at the Tool Locator (`$E10000`, unmodelled).
- [ ] **Step 3: Extract `MemMgr`** into `sim/gsos_mem.h`, unchanged in behaviour, and use it from orcarun. Prove orcarun unchanged: `cvm.bin` built before and after is byte-identical (`cp target/build/cvm.bin /tmp/...` first; `cmp` after). Then implement a2min's side as the Interfaces say.
- [ ] **Step 4: Watch them pass.** `just a2min-gs mm mm-fault page3`: PASS. The VM gates: unchanged, since the VM makes no new call yet; bench identical.
- [ ] **Step 5: Commit** "emulated IIgs 2, 2/10: a2min's Memory Manager, orcarun's own -- a Tool Locator, Quit, and a tripwire on memory nobody owns".

### Task 3: The VM's regions from the Memory Manager; its bank tags in globals

**Files:**
- Create: `target/vm/c/memory.c` (`#pragma noroot`, `segment "core"`); add to `target/vm/c/SOURCES` after `card.c`
- Modify: `target/vm/c/vm.h:120-230`; `main.c` (`vm_entry` calls `regions_init`); `data.c:132`, `gc.c:47,75`; every use of `IMAGE_BASE`, `SRC_BASE`, `FRONT_BASE`, `FRONT_OUT` (`prims.c parse.c compile.c print.c json.c lower.c lex.c repl.c`)
- Modify: `sim/cpu65816.h` (`WDM`: calls `bus.wdm(operand)`; orcarun's bus aborts on it), `sim/a2min.cpp` (the `WDM $A2` hook; ownership always on)
- Modify: `scripts/mutation-vm.sh`, `scripts/bank-gate.py` (rule 5 removed: the data banks are the Memory Manager's), `target/vm/bank0.txt`, `tests/bench/cycles.txt`, `docs/VM.md` (map, "Speed"), `docs/HEAP.md` (a young pointer is `$80bbxxxx`)

**Interfaces:**
- Consumes: Task 1's `HB_AT`, `HB_REGION`; Task 2's Tool Locator and ownership.
- Produces, `vm.h`:
  - `extern uint32_t nursery_base, stage_base, image_base, window_base, scratch_base, src_base, front_base, front_out_base;`
  - `extern uint16_t young_hi, window_hi;`, each `0x8000 | bank`.
  - `NURSERY_BASE`... `FRONT_OUT` name these. `RSET_BASE` is `(window_base + 0xF000UL)`.
  - `IS_YOUNG(p)` is `(HI16(p) == young_hi)`, `IS_WINDOW(p)` is `(HI16(p) == window_hi)`, and the allocator writes `young_hi`. `IS_STATIC` is deleted (unused). The `_Static_assert`s on fixed bases go; their facts become `regions_init`'s.
- Produces, `memory.c`:
  - `uint16_t vm_uid;`
  - `void say(const char *s);` writes to standard output (`GetStdRefNum` 11); Task 8 widens it.
  - `_Noreturn void vm_quit(void);` is `QuitGS` with pcount 2, no pathname, flags 0.
  - `void regions_init(void);`:
    - `vm_uid = MMStartUp()`.
    - Eight `NewHandle(0x10000, vm_uid, attrLocked|attrFixed|attrNoCross|attrNoSpec, 0)`, in the order nursery, stage, image, windows, scratch, source, front, front_out. Each base goes to its global and to `HB_REGION[i]`, and the tags are set.
    - Then `asm { wdm 0xA2 }`.
    - On a refusal: `say("a2nix: the VM needs 8 banks of 64 KB, and the Memory Manager refused the N-th (error $XXXX)\r")`, then `vm_quit()`.
- Produces, a2min: at `WDM $A2` it places the `.nbc` image at `HB_REGION[2]` and the source at `HB_REGION[5]`, as the run's mode needs. Any other `WDM` operand aborts. `A2MIN_MM_TOP=1` makes the Memory Manager grant from the top of the pool down.

- [ ] **Step 1: The failing tests.**
  - Case `regions`: one fixture passes with ownership on.
  - Case `regions-top`: the same with `A2MIN_MM_TOP=1`, regions in banks `$7x`.
  - Case `nomem`: `A2MIN_RAM_BANKS=4`, and the output contains `a2nix: the VM needs 8 banks of 64 KB` and no crash.
  - Ownership is now armed for every run.
- [ ] **Step 2: Watch them fail.** `nix develop -c just a2min-gs regions regions-top nomem`. Expected: `a write to $010010, which no one owns` (the nursery, unasked for).
- [ ] **Step 3: Implement** the Interfaces: memory.c, the tags, the bases, and a2min's hook. With `ORCA/C`'s `<memory.h>` toolbox glue, whatever it links (`_toolErr`, ...) goes on bank-gate's allowlist with the reason.
- [ ] **Step 4: Watch them pass**, then the VM gates.
  - `just bench` is now slower: each tag test is `LDA abs` for `LDA #`, +2 cycles.
  - Compute the total change as a share of the total. At most 0.5%: `just bench-update`, with each benchmark's change explained in VM.md "Speed" and in the commit. More: **stop**, and bring the numbers to the owner before committing (spec, Constraints).
- [ ] **Step 5: Commit** "emulated IIgs 2, 3/10: the VM's regions from the Memory Manager, its tags in globals -- measured".

### Task 4: The C stack from bank 0's largest block; the VM quits through GS/OS

**Files:**
- Modify: `target/vm/c/memory.c` (`stack_init`), `vm.h:105-120`, `main.c` (`vm_entry`), `run.c` (`stack_check`, `stack_need`)
- Modify: `sim/a2min.cpp`. The tripwire reads the floor from `HB_STACK_LO`. `A2MIN_BANK0_FREE=n` sets the largest free bank-0 block, default 20,480 page-aligned. `A2MIN_STACK_TOP` and the fixed `$7000`/`$BFFF` go.
- Modify: `scripts/stack-stress.sh` (steps `A2MIN_BANK0_FREE` by 64 bytes where it stepped `A2MIN_STACK_TOP`), `scripts/bank-gate.py` (rule 4: `STACK_WANT`/`STACK_LEAST`/`STACK_MARGIN` agree between vm.h and a2min), `docs/VM.md` "The C stack", `scripts/mutation-vm.sh`

**Interfaces:**
- Consumes: Task 3's `say`, `vm_quit`, `vm_uid`.
- Produces, `vm.h`:
  - `#define STACK_WANT 0x5000U`, `#define STACK_LEAST 0x2000U`, `#define STACK_MARGIN 0x0400U`.
  - `extern uint16_t stack_floor, stack_min;`, with `stack_min = stack_floor + STACK_MARGIN`.
  - `stack_check` and `stack_need` compare `S` with `stack_min`.
- Produces, `memory.c`, `uint16_t stack_init(void)`:
  - It finds the largest bank-0 block, `NewHandle(n, vm_uid, attrBank|attrFixed|attrLocked|attrNoCross|attrPage, 0)`, by a binary search in 64-byte steps up to `STACK_WANT`.
  - Under `STACK_LEAST`: `say("a2nix: the C stack needs 8192 bytes of bank 0, and N are free\r")`, then `vm_quit()`.
  - It writes `HB_STACK_LO`/`HB_STACK_HI` and returns the top (`block + n - 1`).
- Produces, `vm_entry`: `regions_init(); top = stack_init(); asm { lda top; tcs }`, then `front_entry(); vm_quit();`. The VM never returns from its entry.

- [ ] **Step 1: The failing tests.**
  - Case `stack`: `A2MIN_BANK0_FREE=12288`. `eval-okay-deep-nesting` ends `error: E_NOMEM`, exit 0, and no tripwire.
  - Case `stack-least`: `A2MIN_BANK0_FREE=4096`, and the output contains `the C stack needs 8192 bytes`.
- [ ] **Step 2: Watch them fail.** `just a2min-gs stack stack-least`. Expected: `a write to $BFxx, which no one owns` (today's stack at `$BFFF`).
- [ ] **Step 3: Implement**; `stack-stress.sh` steps the block's size.
- [ ] **Step 4: Watch them pass**, then the VM gates, including `just stack-stress`. A VM rebuilt with a 256-byte margin must still fail it (its self-check).
  - `just bench`: `stack_check` is `CMP abs` for `CMP #`, +2 cycles a check. At the default 20 KB the top is `$xxFF`, so nothing else moves.
  - Apply Task 3's 0.5% rule to the two tasks' total.
- [ ] **Step 5: Commit** "emulated IIgs 2, 4/10: the C stack from bank 0's largest block, 8 KB at least -- the VM quits through GS/OS".

### Task 5: The card found by its Your Card slot, reached by long address

**Files:**
- Modify: `target/vm/c/card.c`. Its accessors (`:47-80`) and byte loops use `>0xE0C080,x`. `card_find` (`:82`) reads `$E0C02D`.
- Modify: `sim/a2min.cpp`:
  - Slot I/O is decoded in banks `$00`, `$01`, `$E0` and `$E1`.
  - `$C02D` reads `1 << slot`, the card's slot, also under `A2MIN_NO_CARD`, whose slot reads `$00`.
  - Reading or writing `$C0n0`-`$C0nF` of a slot whose bit is clear ends the run: `error: a read of slot N's registers, which is not set to Your Card`.
- Modify: `scripts/mutation-vm.sh`, `docs/VM.md`, `docs/CARD-ISA.md` (how the VM finds the card)

**Interfaces:**
- Produces, `card_find()`: for n = 7 down to 1 with bit n of `$E0C02D` set, the ID at `$E0C0(8+n)1`. `$A2` gives `slot_x = n * 16`; none gives `slot_x = 0`, as today.

- [ ] **Step 1: The failing test.** Case `slots`: `eval-okay-hashstring-algos` (SHA-256 on the card) passes with the card in slot 4.
- [ ] **Step 2: Watch it fail.** `just a2min-gs slots`. Expected: `a read of slot 7's registers, which is not set to Your Card` (today's scan starts at 7).
- [ ] **Step 3: Implement.** The long addressing itself is proven by Task 7, where the data bank register stops being 0.
- [ ] **Step 4: Watch it pass**, then the VM gates.
  - `just bench`: expect +1 cycle a card access (`LDA long,X` 5 against `LDA abs,X` 4). Each benchmark's change is explained and recorded.
  - Tasks 3-5 together over 0.5%: **stop**, as Task 3 says. If the loops' share is large, the cheaper form is to set the data bank to `$E0` around a loop (`PHB`... `PLB`), measured both ways.
- [ ] **Step 5: Commit** "emulated IIgs 2, 5/10: the card found by its Your Card slot ($C02D), reached at $E0C0nX".

### Task 6: a2min loads and launches an OMF program as GS/OS does

**Files:**
- Create: `sim/omf_load.h`: orcarun's loader (`sim/orcarun.cpp:513-724`) and `write_symbol_map` (`:1726-1760`), over a placer the caller gives
- Modify: `sim/orcarun.cpp` (uses it, `--omf2bin` too), `sim/a2min.cpp` (`--run-app FILE`)
- Modify: justfile `gsapp` (also `mmtest.omf`, `mmfault.omf`)

**Interfaces:**
- Consumes: Task 2's `MemMgr`, `mmtest.c`, `mmfault.c`.
- Produces, `a2min --run-app FILE.omf` (no card verbs needed):
  - Each static segment is loaded where the Memory Manager grants it: one bank each, never banks 0 or 1, `ALIGN` honoured, and every relocation applied.
  - The direct-page/stack segment, or 4 KB when there is none, comes from bank 0.
  - At entry: `A` = the user ID, `D` = the direct page, `S` = its top, `DBR = $00`, `PBR`/`PC` = the first static segment's entry.
  - `QuitGS` ends the run with exit 0. An `RTL` from the entry ends it with `error: the program returned instead of calling Quit`, exit 3.
- Produces: the VM modes (`--run-nbc` and the rest) accept an OMF file the same way, which Task 7 uses.

- [ ] **Step 1: The failing test.** Cases `app` (`mmtest.omf`, the four lines) and `app-fault` (`mmfault.omf`, ownership).
- [ ] **Step 2: Watch them fail.** `just a2min-gs app app-fault`. Expected: a2min refuses `--run-app`.
- [ ] **Step 3: Extract the loader** and prove orcarun unchanged (`cvm.bin` byte-identical, as in Task 2). Then implement the launch.
- [ ] **Step 4: Watch them pass**, with every earlier case. The VM gates are unchanged (no VM change).
- [ ] **Step 5: Commit** "emulated IIgs 2, 6/10: a2min launches an OMF program as GS/OS does -- the Loader orcarun has, DBR not the program's".

### Task 7: The VM is that program: `cvm.omf` everywhere

**Files:**
- Modify: `target/vm/c/main.c`. `vm_entry` starts with `asm { phk; plb }`, before anything reads a global.
- Modify: `nix/pkgs/orca-toolchain.nix`. `orcabuild -o X.omf` links without flattening, keeping `X.sym`.
- Modify: the justfile `cvm` recipe (`cvm.omf` and `cvm.sym`, no `cvm.bin`) and the flake's VM build.
- Modify: every script and check that passes `cvm.bin`: `scripts/scoreboard.py`, `quiet-clock.sh`, `orca-lint-selftest.sh`, `verb-economics.py`, `front-diff.py`, `repl-session.py`, `mutation-vm.sh` (its `build()`), `small-card.sh`, `stack-stress.sh`, `bank-gate.py`; the justfile (26 lines); and `flake.nix` (16).
- Modify: `sim/a2min.cpp`:
  - The VM is launched by Task 6's path.
  - `hb_base` is found in the main segment.
  - `A2MIN_SYMBOLS` takes the linker's `cvm.sym`, turned into addresses by the loader's segment bases.
- Modify: `scripts/bank-gate.py`. Rules 1-3 apply to the main load segment (its size the ratchet in `target/vm/bank0.txt`, renamed in the docs "the main segment"). Rule 4 is Task 4's. Rule 5: the load file holds code and the main segment only.
- Modify: `docs/VM.md` (the memory map rewritten: the main segment, the regions, the stack block), `docs/TOOLCHAIN.md`, `docs/RUNNING.md` Route 0, `docs/STATUS.md` ("Bank 0"), `docs/DECISIONS.md` (D34, as the spec names it: the VM is a GS/OS application, memory from the Memory Manager, the same binary on a2min and MAME, and the ROM's `requireFile`; with this plan's calls 1-8)

**Interfaces:**
- Consumes: everything above.
- Produces: `target/build/cvm.omf`, the one VM binary, and `target/build/cvm.sym`.

- [ ] **Step 1: The failing test.** `just fixtures` with the recipe passing `cvm.omf`.
- [ ] **Step 2: Watch it fail.** Expected: a wrong answer or a tripwire, from globals read with `DBR = $00`, or the card not found at bank 0's `$C0nX`.
- [ ] **Step 3: Implement**, `PHK`/`PLB` first. Then the build, the scripts, a2min and bank-gate.
- [ ] **Step 4: Watch it pass**, then every VM gate on `cvm.omf`.
  - `just bench` must equal Task 5's record to the cycle: the same instructions, the same `$xxFF` stack top. A difference is found and explained before committing.
  - `grep -rn 'cvm\.bin' justfile flake.nix scripts sim` finds only comments about the past, or nothing.
- [ ] **Step 5: Commit** "emulated IIgs 2, 7/10: the VM is a GS/OS application -- one load file, a2min launches it as GS/OS will; D34".

### Task 8: The console: standard input and output when given, `.CONSOLE` when not

**Files:**
- Modify: `target/vm/c/repl.c`, `memory.c` (`say` writes to the console)
- Modify: `sim/a2min.cpp`:
  - `A2MIN_NO_STD=1`: `GetStdRefNum` answers ref 0.
  - `Open(".CONSOLE")` gives a ref on standard input and output.
  - Writes to `$C029` and `$C051` in the I/O banks are accepted as soft switches.
- Modify: `scripts/repl-session.py` (`--console`), the flake's `repl` check (both ways), `docs/COMPILER.md` (M3), `docs/RUNNING.md`
- Create: `tests/repl/console.txt`, `tests/repl/console.exp`

**Interfaces:**
- Produces, `repl.c`, `void console_init(void)`:
  - It tries standard input and output (`GetStdRefNum` 10, 11). An error or ref 0 opens `.CONSOLE` (access 3) for both.
  - On `.CONSOLE` it:
    - turns super hi-res off (`$E0C029` bit 7 clear, `$E0C051` written, 8-bit);
    - prints the banner `a2nix REPL: N bytes of C stack`;
    - echoes each typed character;
    - erases one for Delete (`$7F`) or Ctrl-H by echoing BS SP BS;
    - takes Ctrl-D (`$04`) on an empty line as the end of input.
  - On standard I/O nothing changes (`checks.repl`'s transcript stays as it is).

- [ ] **Step 1: The failing test.**
  - `tests/repl/console.txt` holds: `1 + 2`, `1 + 23` + Delete (`$7F`) giving `1 + 2`, an 85-character line (`builtins.stringLength "` + 60 `a`s + `"`), then Ctrl-D.
  - `.exp` holds the host's answers.
  - `repl-session.py --console` runs `A2MIN_NO_STD=1 a2min --repl`. It expects the banner, then per line the prompt, the echo (Delete as BS SP BS), a newline and the answer.
- [ ] **Step 2: Watch it fail.** `python3 scripts/repl-session.py --console --session console ...`. Expected: no prompt (writes to ref 0 fail).
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Watch it pass**, with `just repl-session` (standard I/O, unchanged) and the VM gates.
- [ ] **Step 5: Commit** "emulated IIgs 2, 8/10: the REPL on .CONSOLE when no shell gives it standard I/O -- echo, Delete, Ctrl-D".

### Task 9: The disks that boot into the REPL, on MAME

**Files:**
- Create: `target/a2gs/launch.c`. It is `Start`: `QuitGS` to `/A2NIX/CVM`. If GS/OS refuses (no volume, no file), it writes `a2nix: cannot launch /A2NIX/CVM: error $XXXX` to `.CONSOLE`, with the text screen on.
- Create: `nix/lib/mkA2gsVolume.nix`. A fresh 800 KB ProDOS volume of the given files: `cadius CREATEVOLUME`, `ADDFOLDER`/`ADDFILE`, each file read back and compared (as `mkA2gsDisk` does).
- Modify: `flake.nix`:
  - `a2gs-launch`;
  - `a2gs-disk-repl` (`mkA2gsDisk` with `start = launch`);
  - `a2gs-disk-vm` (volume `A2NIX`: `CVM#B3DB03` from `cvm.omf`, `Data/HELLO.TXT#040000` from `tests/a2gs/data/hello.txt`).
- Create: `tests/a2gs/repl-boot.a2gs`, `tests/a2gs/data/hello.txt` (`hello from the IIgs\n`), `scripts/a2gs-repl-boot.sh` (exit 77 without the ROM), justfile `a2gs-repl-boot`

**Interfaces:**
- Consumes: `cvm.omf` (Task 7), `.CONSOLE` (Task 8), plan 1's `a2gs` harness (`start --disk A --disk B`, `wait-text`, `type`, `key`).
- Produces: `.#a2gs-disk-repl`, `.#a2gs-disk-vm`; the boot-to-prompt measurement.

- [ ] **Step 1: The failing test.** `tests/a2gs/repl-boot.a2gs`:
  - `wait-text "(?m)^a2nix REPL: [0-9]+ bytes of C stack" --timeout 180`;
  - `type "1 + 2\r"`, then `wait-text "(?m)^3$"`;
  - `type "builtins.hashString \"sha256\" \"abc\"\r"`, then `wait-text "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"`;
  - `key Ctrl+D`, then `sleep 5` (the machine still answers: GS/OS's Quit path).

  `a2gs-repl-boot.sh` runs it with the card, and again with `--no-card`, where the hash comes from the CPU.
- [ ] **Step 2: Watch it fail.** `nix develop -c just a2gs-repl-boot`. Expected: the disks do not exist (evaluation fails).
- [ ] **Step 3: Implement**, and build both disks (their read-back checks pass).
- [ ] **Step 4: Watch it pass** both ways. Record in EMULATOR.md the emulated and wall time to the banner, and the stack GS/OS granted (the banner's N).
- [ ] **Step 5: Commit** "emulated IIgs 2, 9/10: the IIgs boots into our REPL -- a launcher on the release's disk, the VM on its own volume".

### Task 10: `just a2gs-repl`: the finish line, and what it taught

**Files:**
- Create: `tests/a2gs/repl.txt`, `tests/a2gs/repl.exp`, `scripts/a2gs-repl.py`, justfile `a2gs-repl` (exit 77 without the ROM)
- Modify: `docs/EMULATOR.md` (findings), `docs/RUNNING.md` (Route 3: the REPL), `README.md` (quick start points to Route 3), `docs/STATUS.md` (roadmap item 0 done; item 3, M3 on the real machine, its MAME half done), `docs/COMPILER.md`

**Interfaces:**
- Consumes: Task 9's disks.
- Produces: `scripts/a2gs-repl.py`:
  - `[--update] [--session tests/a2gs/repl.txt]`. It starts a machine with both disks and waits for the banner.
  - For each line it types the line and Return, waits for the next `nix> `, and compares the rows between with the `.exp` answer. A long answer wraps at 80 columns, and the rows are joined before comparing.
  - Then it types Ctrl-D.
  - It prints each line's emulated seconds beside a2min's cycles for the same line. That number is `a2min --run-nix` on the line, as bench.py reads cycles.
  - `--update` writes `.exp` from `nix-instantiate --eval --strict -E` on each line, with `/A2NIX/Data/` rewritten to `tests/a2gs/data/`.

- [ ] **Step 1: The failing test.** `tests/a2gs/repl.txt`, ASCII only:
  - from `tests/repl/light.txt`: `1 + 2 * 3`, `"hello" + " " + "world"`, `{ b = 2; a = 1; }`, `let x = 5; y = x * x; in y`, `builtins.map (x: x * 2) [ 1 2 3 ]`, `builtins.toJSON { a = [ 1 2 { b = null; } ]; c = "s"; }`, `builtins.tryEval (throw "caught")`, `builtins.hashString "sha256" "abc"`;
  - `(derivation { name = "x"; system = "y"; builder = "/b"; }).outPath`;
  - `builtins.readFile /A2NIX/Data/hello.txt`;
  - `let f = n: if n == 0 then 0 else 1 + f (n - 1); in f 200`;
  - `builtins.length (builtins.genList (x: toString x) 3000)`, which promotes to the card;
  - one line over 80 columns.

  Run `--update` and read every answer against the host's (D7).
- [ ] **Step 2: Watch it fail.** `nix develop -c just a2gs-repl` before the driver exists: the recipe fails. Then plant a wrong answer in a scratch copy of `.exp`; the driver must fail naming the line (its own self-check).
- [ ] **Step 3: Implement** the driver.
- [ ] **Step 4: Watch it pass.** Record the findings in EMULATOR.md (spec section 6):
  - boot to prompt;
  - per-line MAME time against a2min's cycles, and the `$Cxxx` slowdown MAME models against a2min's;
  - the stack and banks GS/OS granted;
  - how deep `eval-okay-deep-nesting` and `eval-okay-derivation-chain` get on MAME, typed as lines and compared with a2min;
  - the card under GS/OS (discovery by `$C02D`, interrupts on);
  - what broke on the way and why;
  - the open questions only the real machine will answer.
- [ ] **Step 5: Docs and commit.** RUNNING.md Route 3 gains "the REPL": the two disks, `just a2gs-repl`, what to type, troubleshooting. Then the README quick start, COMPILER.md, and STATUS: roadmap item 0 done, the L4, L5 and L7 rows and M3 updated. Commit "emulated IIgs 2, 10/10: our REPL answers on the emulated IIgs -- just a2gs-repl, the host's answers, measured". Then `nix flake check` in the background, and push main when it passes.
