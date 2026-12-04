# The emulated IIgs: GS/OS in MAME, with the card, our REPL, and a harness -- Design

Owner: Chris. Written 2026-12-03 from the brainstorm of that day. Status: draft for approval.

**Decided by the owner:** the finish line (our REPL answers on the emulated
machine); approach A (a real GS/OS application, the same binary on a2min);
the ROM by `requireFile`, added by hand; Nix derivations for the machine; a
harness with screenshots, keyboard and mouse; the setup documented.

**Calls the designer made, for the owner to check:**
- GS/OS 6.0.4 rather than 6.0.1.
- The harness is a Lua script in MAME plus a command-line tool.
- A small proof program before the VM's big change.
- Regions placed by the Loader first, `NewHandle` second.
- The speed limit: 0.5% of the benchmarks' total.
- The C stack sized at start-up, so the depth gates speak for a2min, and MAME's depth is measured and recorded.
- The card at `$E0C0nX`.
- No imports from the disk this round; `readFile` from it instead.

## Intent

The physical card is far off: the carrier is order-ready but not fabricated,
and there is no IIgs on the bench. Everything the software side has proved
ran on a2min, which is deliberately not an Apple IIgs: no ROM, no GS/OS, no
interrupts, no Memory Manager, and a machine the VM owns outright.

The next most realistic thing is a whole emulated IIgs: Apple's ROM, real
GS/OS, the Verilated card in a slot, and our software installed on a disk
built by Nix. The point is to run it, see what breaks, and learn what the
real machine will need, and to know how it all works today. An agent (Claude)
must be able to drive that machine by itself, unattended: boot it, type, use
the mouse, read the screen and take screenshots.

**The finish line for this round (owner, 2026-12-03):** our REPL, launched
by GS/OS from a Nix-built disk on an emulated IIgs with the card in a slot,
answers a typed Nix line on the emulated screen, as the host does. A findings
document records what was learned on the way.

## What exists today

- `.#mame-a2nix`: MAME 0.289 with `mame/a2nix.cpp` (the Verilated card as an
  a2bus slot device) injected. Packaged and verified at build time, but it
  has **never been built or run** on the owner's machine.
- `scripts/run-m2.sh`, `mame/debug/m2.txt`: M2 under MAME's debugger, with no OS
  (RUNNING.md Route 1). `scripts/mkdisk.sh` / `just disk`: a non-bootable
  ProDOS image with a 6502 demo (Route 2).
- The VM (`target/vm/c`, VM.md) is a **flat binary for a2min**. `omf2bin`
  flattens ORCA's OMF load file into fixed banks (code in banks 4, 6, 8-12)
  plus a stub at `$2000`. The VM owns fixed regions: bank 0 `$0300-$0340`
  (the harness contract), `$2000-$6FFF` (globals and runtime), `$7000-$BFFF`
  (a 20 KB C stack), the nursery in bank 1, and full banks 2, 3, 5, 7, 13,
  14 and 15. Under GS/OS, banks 0 and 1 belong to the system, and the
  Memory Manager owns all memory.
- The REPL (`repl.c`, `print.c`) reads and writes through `GetStdRefNum`
  (`$2037`), the standard input and output a shell opens. Launched by GS/OS
  with no shell, nothing is open.
- `card_find` (`card.c`) finds the card by reading `$C0n1` in slots 7 down to 1.
  On a real IIgs, `$C0E0-$C0EF` are the IWM's soft switches. Reading
  `$C0E1` moves a disk drive's phase line, a side effect under GS/OS.
- `orcarun` (`sim/orcarun.cpp`, TOOLCHAIN.md) already implements in C a GS/OS
  **Loader** for OMF v1/v2 (every record type ORCA's linker emits) and a
  **Memory Manager** (real handle records, NewHandle attributes honoured).

## Found while designing (2026-12-03)

- **The ROMs.** archive.org holds MAME's non-merged 0.289 set. Its
  `apple2gs.zip` (174 KB, SHA-1 `69cff7f1…`, SHA-256
  `sha256-lvd8n89yhUQt+83apP0ReYIBNr3mXo3uy01B2j2qVX8=`) has the four files
  RUNNING.md's table lists, every CRC matching. `mame -verifyroms apple2gs`:
  good. A copy is in the owner's `~/.local/share/gs-os-nix/roms/` and in the
  Nix store (`nix-store --add-fixed sha256`).
- **GS/OS.** System 6.0.4 (2016, free to download) is published as
  ProDOS-order 800 KB images, which `cadius` reads directly. Its
  `System.Disk.po` has MD5 `a2af21d0640abfc5f5919dce4299a104`, matching the
  release's own `MD5.txt`. Apple's 6.0.1 is only Mac `.sea` archives.
- **A spike** (stock MAME 0.289, these ROMs, 6.0.4's `System.Disk.po` in
  `flop3`, `-video none -nothrottle`, an autoboot Lua script) **booted to the
  Finder in 90 emulated seconds, about 12 s of wall time (7.5× real speed)**.
  The Lua script read the 40-column text page out of bank `$E0`, and
  `video:snapshot()` wrote PNGs (704 × 231) with no window open.
- **The owner's login environment sets `LD_LIBRARY_PATH`** to a host
  `alsa-lib` built against a newer glibc. MAME from the flake dies at start
  (`GLIBC_2.43 not found`) unless it is cleared.
- **MAME's IIgs** offers 1 to 8 MB of RAM (2 MB by default), 3.5" drives
  `flop3`/`flop4` (`.po`, `.2mg`), and mass-storage cards for any slot: CFFA
  2.0, Apple's High-Speed SCSI, the Vulcan IDE (IIgs version) and more.
- **The card's MAME device saves almost none of its state** (`save_item` of
  the IRQ line only; the Verilated model is not saved). A MAME save state
  taken after the card has been used does not restore the card.
- **The VM reaches the card through the data bank register.** `card.c` reads
  and writes the card's registers as `lda $C080,x`, which is absolute
  addressing, so it goes to bank DBR. a2min leaves DBR at 0. Under GS/OS,
  DBR is the bank where the Loader put the program's globals, so the same
  instruction would read plain RAM, not the card. I/O is always at
  `$E0C000-$E0CFFF` (and in banks 0 and 1 unless shadowing hides it), so the
  card's accesses become absolute long (`lda $E0C080,x`): one more cycle an
  access, against a bus cycle the IIgs stretches to 1 MHz anyway. a2min has
  to decode the card in bank `$E0` too. The same goes for every other
  absolute address the VM uses as a constant: the harness contract at
  `$0300`, and any region the code addresses without a 32-bit pointer.

## Goals

1. **The machine, built by Nix.** One command starts an emulated IIgs with
   chosen virtual hardware: ROM 3, a RAM size, the card in a chosen slot,
   and a boot disk holding GS/OS and our software. Everything is pinned: the
   ROMs by hash, GS/OS's images by hash, MAME and the card by the flake.
2. **A harness for an agent.** A command-line tool that drives a running
   machine:
   - start and stop it, headless at full speed or in a window;
   - type text and press keys and chords (Return, Esc, arrows, Control,
     Open-Apple, Option);
   - move the mouse to a screen position, click and drag;
   - read the text screen (40 and 80 columns) as plain text;
   - take screenshots;
   - wait for text to appear, with a timeout in emulated time;
   - read and write memory;
   - run a script of these steps in one go, for repeatable checks;
   - keep a log of each session.
3. **The VM as a real GS/OS application (approach A, owner).** The GS/OS
   Loader loads it and places it. At start-up it asks the Memory Manager for
   its regions, and keeps where they landed. It reads and writes the console
   when there is no shell, finds the card without touching other slots' soft
   switches, and quits back to GS/OS. a2min runs **the same binary**, with a
   Loader and a Memory Manager of its own, so every existing gate speaks for
   what MAME runs.
4. **Our REPL on the emulated machine.** The disk boots straight into the
   REPL, with no Finder and no mouse. A scripted session types Nix lines and
   compares the screen with the host's answers. It includes at least one line
   that uses the card (`builtins.hashString "sha256"`, a derivation's path).
5. **Documentation (owner: "add to the readme ... about the setup and
   what's needed").** RUNNING.md gets a new route covering what is needed,
   the one manual step (the ROM), the commands, the harness and
   troubleshooting. The README's quick start points to it. A findings
   document records what the round taught.

## Non-goals

- The ORCA shell or GNO/ME as the REPL's host. The ORCA shell is sold, not
  free; GNO is a large dependency. Either can come later. The REPL stays able
  to use standard input and output when a shell provides them.
- A desktop (Finder-launched, windowed) application.
- Timing fidelity beyond what MAME models, and speed work.
- Changes to the card's RTL (`mem_ready` and the card clock are hardware plan 2).
- Writing files (L7: the store, the `.drv` on disk).
- Running MAME checks in `nix flake check` on machines without the ROM.
- Long lists tasks 6-8 (parked, owner 2026-12-03).

## Anti-goals

- **The ROM in the repository, or a URL to it** (D13 and RUNNING.md stand;
  owner, 2026-12-03). The flake pins its hash with `requireFile`, and the
  owner adds the file by hand.
- **A second VM binary.** If MAME runs a build that a2min does not gate,
  MAME's results say nothing about the gates, and the gates say nothing
  about MAME.
- **A slower VM without explanation** (D29: `just bench`). The fixed banks
  becoming variables may cost cycles. Measure it, explain it, record it.
- **A wrong answer.** On MAME, the REPL gives the host's answer or an error,
  as everywhere else (D7).
- **A harness that guesses.** A command that cannot do what it was asked
  (text not found, the machine died, an unknown key) fails loudly with what
  it saw, never "probably fine".
- **Unreproducible runs.** Each session starts from Nix-built defaults
  (disk, Control Panel settings, MAME configuration), not from whatever the
  last session left, unless asked to keep them.

## Constraints

- **MAME 0.289**, pinned by the flake lock; the ROM's hash belongs to it.
- **`.#mame-a2nix` compiles MAME from source**: a long build, heavy on memory.
  It runs alone, in the background, like every long job (vm-change skill).
- **Bank 0 under GS/OS is scarce and shared.** The 65816's direct page and
  stack must be in bank 0. The VM wants a 20 KB C stack with its
  `STACK_FLOOR`/`STACK_MIN` scheme. `eval-okay-deep-nesting` (250 levels at
  ~72 bytes) and `eval-okay-derivation-chain` (16 at ~1.1 KB) fit only in
  about that. How much bank 0 GS/OS 6.0.4 can give, with its tools loaded, is
  unknown until measured. A load file whose stack segment asks for more than
  GS/OS has fails at launch, and so the unattended boot fails. See "The C
  stack" in section 4 for how this is handled.
- **The data bank register is not 0 under GS/OS** (see "Found while
  designing"). Every access the VM makes by absolute address -- the card's
  registers, page 3, fixed regions -- is found and made long or pointer-based.
- **Speed** (D29; my call, the owner may set another number): the change to
  variable or relocated region addresses should cost at most **0.5% of `just
  bench`'s total**, each benchmark explained. Past that, the builder stops
  and brings the measurement to the owner before committing. The cycle
  budgets matter too: the scoreboard runs under a2min's budget, and a slower
  VM can push a test over it and off the ratchet.
- **The nursery's bank is in every young pointer** (`$80bbxxxx`: bit 31, then
  the bank). It must be one whole bank, bank-aligned. A 64 KB `NewHandle`
  that may not cross a bank is bank-aligned. The same goes for any other
  region the code addresses as a whole bank.
- **The VM's regions fill about nine banks**, plus code in about five more,
  so the machine needs well over 1 MB free. Default the machine to 8 MB.
- **Under GS/OS, interrupts are on** (VBL, ADB, the clock). The card's IRQ stays
  disabled (`CTRL` `IRQ_EN` is never set). An interrupt mid-protocol on the
  card's registers must be harmless: nothing in an interrupt handler touches
  the card. The C stack's margin must cover what an interrupt pushes.
- **The Control Panel's slot settings live in battery RAM.** MAME keeps
  them in `nvram/apple2gs/rtc`. A slot holding a card must be set to
  "Your Card". The harness supplies that battery RAM.
- **GS/OS 6.0.4's images are free to fetch** but are Apple's software, so the
  flake fetches them by URL and hash and never vendors them. SOURCES.md gets
  their entries. The ROM's entry gives its hashes and no location.
- **D7 holds**: the REPL session's expected answers are the host's, from
  `nix-instantiate --eval --strict` or `nix repl`, never a model's.
- **The owner's `LD_LIBRARY_PATH`** must not reach MAME.

## Approaches

**How the VM becomes something GS/OS runs.** Considered:

- **A. A real GS/OS application -- chosen (owner, 2026-12-03).** The GS/OS
  Loader loads and relocates the OMF load file. The VM allocates its regions
  from the Memory Manager at start, and its fixed-bank constants become
  variables. This is what the real machine needs anyway. It costs the most:
  a2min needs a Loader and Memory Manager (lifted from `orcarun`), every
  fixed address in the VM is audited, and the benchmarks may move.
- **B. The flat binary behind a small launcher.** A small GS/OS program
  reserves the exact fixed banks with `NewHandle` at fixed addresses, copies
  the flat binary in and jumps to it. It runs sooner, but banks 0 and 1 are
  GS/OS's, so the nursery, the globals and the C stack still have to move.
  The launcher is thrown away once A is done. Rejected: most of A's work,
  for a result that is then discarded.
- **C. A shell (ORCA or GNO) as the host.** It gives standard input and
  output for free, but still needs A or B for memory, and the ORCA shell is
  a purchase. Not this round.

**How the ROM reaches the build.** Considered:

- **`requireFile`, added by hand -- chosen (owner).** The flake pins the hash,
  the repository names no location, and the owner runs `nix-store
  --add-fixed sha256 apple2gs.zip` once. A Nix garbage collection can drop it,
  so the docs say to keep the file and how to add it again.
- **`fetchurl` from archive.org.** No setup on a fresh clone, but it reverses
  D13 and points an open-hardware repository at Apple's copyrighted ROM.
  Rejected.

**How the harness talks to MAME.** Designer's call:

- **A Lua script inside MAME, polled each frame for commands from a session
  directory, with a command-line tool outside -- chosen.** MAME 0.289's Lua
  has what is needed: posting keys (`natkeyboard`), the input ports, reading
  and writing memory (`spaces["program"]`), memory taps, snapshots,
  emulated time and exit. The spike proved memory reads, snapshots and
  timing. The command-line tool lets an agent use it from a shell, and a
  script mode lets `just` recipes and checks use it.
- **MAME's debugger** (`-debug` scripts, as M2 uses). Good for loading and
  dumping, but it cannot type or move the mouse, and is awkward to drive
  interactively. Rejected as the base; still there for M2.
- **An MCP server around MAME.** Possible later, on top of the command-line
  tool. Not needed for an agent with a shell.

**Which GS/OS.** Designer's call: **6.0.4**, because it is free, its
ProDOS-order images need no Mac unpacking, and it is the newest. 6.0.1 is
only Mac archives; the single-disk 6.0.1 cut-downs are someone's trimming of
unknown provenance.

## The design

### 1. The machine (Nix)

- **`apple2gs-rom`**: `requireFile { name = "apple2gs.zip"; sha256 = …; }`.
  Its message says what the file is (MAME 0.289's `apple2gs` set), the four
  CRCs, and the `nix-store --add-fixed` command. It says nothing about where
  to get it.
- **`gsos-604`**: the release's 800 KB images, fetched by URL and hash:
  `System.Disk.po` at least, and others only if the boot disk needs files
  from them.
- **`a2gs-disk`**: a bootable ProDOS volume, built with `cadius`. It holds
  what GS/OS needs to boot, copied from `System.Disk.po` with resource forks
  and file types intact, and the boot blocks. It also holds our VM's GS/OS
  load file, set up so that GS/OS runs it **instead of the Finder** after boot
  (GS/OS starts `*/System/Start`), plus a data folder holding a file or two
  for `builtins.readFile` and `builtins.pathExists` by absolute GS/OS path,
  so the file builtins are tried on real GS/OS. Not imports: a typed line
  refuses `import` today (`lower.c`'s `lx_import`), and fixing that is
  roadmap item 2, not this round (my call). Which controller it boots from
  is the builder's to find out:
  a 32 MB image on a mass-storage card, or two 3.5" disks if no card boots
  simply. The requirement is that it boots unattended into the REPL.
- **A battery-RAM image** with the card's slot (and the disk card's, if any)
  set to "Your Card", generated reproducibly: a script that sets the bytes
  and the checksum, or settings captured once and kept as a fixture. Either
  is fine, as long as it is reproducible and its origin is written down.
- **`nix run .#a2gs`**: the harness's command-line tool, with `.#mame-a2nix`,
  the ROM, the disk and the battery RAM on its path. It clears `LD_LIBRARY_PATH`
  before starting MAME. The virtual hardware comes from flags with defaults:
  `--ram 8M`, `--card-slot`, `--disk`, `--window`/headless, `--throttle`.
- **A probe before our VM runs.** Once the machine boots with the card, the
  harness's memory read of the card's ID register (`$C0n1` = `$A2`) shows the
  card is there.

### 2. The harness

- **Sessions.** `a2gs start [--name N] [machine flags]` starts MAME in the
  background with the harness's Lua script and a fresh session directory
  (control files, log, snapshots, a copy of the disk, the battery RAM and
  MAME's configuration). `a2gs stop`, `a2gs status`. Commands go to the
  newest session by default, or to one named with `--name`. A crashed or
  exited MAME is reported as such, with its last log lines.
- **Commands**:
  - `type TEXT`, with escapes for Return and the like;
  - `key KEY…` for keys and chords (Open-Apple-Q, Control-Reset,
    Control-Open-Apple-Esc for the Control Panel);
  - `mouse move X Y`, `mouse click [X Y]`, `mouse drag X1 Y1 X2 Y2`, in screen
    pixels of the current mode;
  - `text` (the 40- or 80-column text screen, whichever is showing, as
    UTF-8, inverse and MouseText mapped);
  - `shot FILE.png` (the snapshot, rescaled to a sane aspect, 2× vertically);
  - `wait-text REGEX [--timeout EMULATED-SECONDS]`;
  - `peek ADDR [LEN]` and `poke ADDR BYTES` (24-bit addresses);
  - `run SCRIPT` (one step a line; stops at the first failure, with a
    transcript);
  - `log`.
  - Times in scripts are emulated time, so a script replays the same way.
- **The mouse** is the least proved. MAME's IIgs reads the mouse through its
  emulated ADB microcontroller from relative inputs. Moving to an absolute
  position may need a closed loop (move by deltas, read where the cursor is)
  or a memory tap on the mouse's data. The builder proves it early with a
  test: open the Finder's Special menu with a click, and check by screenshot.
- **Save states** are offered but refuse (or warn loudly) once the card has
  been used, since its state is not saved. With our VM launched at boot,
  "boot once, save, restore" covers the stretch before the VM starts at most.
- **Self-tests** (`just a2gs-selftest`, skipped with exit 77 without the ROM,
  as `run-m2.sh` is): boot to the Finder, read the text screen on the boot
  banner, open a menu with the mouse, open the Control Panel CDA with keys,
  read the card's ID, and show that a command that should fail does.

### 3. A small proof program before the VM

A short ORCA/C program, built as a GS/OS application, launched by the boot
disk in the VM's place. It:

- opens `.CONSOLE` and writes to it;
- finds the card by the safe method (below);
- hashes `"abc"` on the card;
- prints the digest;
- reads a line and echoes it;
- quits.

It proves, cheaply and before the big change, the parts the VM will rely
on: an ORCA/C program as GS/OS loads it, launched at boot, the console
without a shell, and the card under GS/OS with interrupts on. The builder
may fold it into the VM's work if each of those is already proved some
other way.

### 4. The VM as a GS/OS application

- **The load file.** `orcalink`'s OMF output is the program GS/OS runs (an
  S16 or EXE, the builder's call), with a direct-page/stack segment sized
  for the C stack. `omf2bin` stays for whatever still needs a flat image.
- **Memory.** Each region VM.md's map gives a whole bank (the nursery, the
  stage, the `.nbc` image, the windows and remembered set, scratch, and the
  compiler's three) comes from GS/OS, not a constant. Two ways, tried in
  this order:
  1. **Regions as load-file segments the Loader places** (zero-filled,
     bank-aligned, a bank each). The Loader relocates every reference, so
     the code keeps compare-with-constant and load-a-constant forms, and
     nothing costs cycles. The builder first checks that ORCA/C and its
     linker can declare such a segment and take its address as a relocated
     constant (a small assembly file is fine), and that GS/OS's Loader
     honours bank alignment for it.
  2. **`NewHandle` at start** (locked, fixed, never crossing a bank), with
     the banks kept in globals. This costs a global read wherever a constant
     was; the speed constraint above decides whether it is acceptable.

  A refusal from either is a clean message on the console, never a crash.
  The harness contract
  (`$0300`-`$0340`: result, DIAG, the stress flags, STATS) moves into
  memory the VM owns. a2min must still find and set it, by a mechanism the
  builder chooses (for example a fixed signature a2min searches for, or the
  symbol map). Nothing is written to page 3 under GS/OS.
- **The C stack (my call, for the owner to check).** It is sized at start-up,
  not fixed in the load file:
  - The load file asks only for a small stack, one GS/OS can always grant,
    so the boot never fails on it.
  - At start the VM asks the Memory Manager for the largest bank-0 block it
    can get, up to today's 20 KB and no less than a stated minimum. Under
    the minimum it says so and quits.
  - It switches S onto that block. `STACK_FLOOR`/`STACK_MIN` become values
    computed from the block, and every stack check stays exact against them.
  - Going deeper than the block allows is today's clean stack error, never
    a wrong answer.

  a2min's Memory Manager grants the full 20 KB, so the depth fixtures,
  `just stack-stress` and VM.md's depth table keep speaking for a2min.
  `stack-stress` already runs the VM at every stack size, so the checks are
  proved for a smaller grant. The findings record what GS/OS 6.0.4 granted
  and how deep `eval-okay-deep-nesting` and `eval-okay-derivation-chain` get
  on MAME. Rejected: lowering the depth fixtures for every machine
  (a2min's gates would lose depth they test today, for a number not yet
  measured).
- **The card's registers** by absolute long addressing (`$E0C0nX`), in
  a2min as on the IIgs. Measure the cost in `just bench` (expected: one
  cycle per card access).
- **The console.** If `GetStdRefNum` gives an open standard input and output
  (a shell is present), use them as today. Otherwise open `.CONSOLE`. The
  prompt, line reading and printing behave as `checks.repl` expects.
- **The card.** Find it without reading any slot's `$C0nX` blindly: a slot
  given by configuration (a file on the boot disk, or a GS/OS variable),
  or a signature the card shows where reading is harmless (its `$Cn00` or
  `$C800` space, which the MAME device already serves through `read_c800`),
  or the battery RAM's "Your Card" slots. The builder picks one and records
  why. a2min and MAME find the card the same way.
- **Exit.** `Quit` back to GS/OS. Under the boot-to-REPL setup that means
  Quit goes to whatever is next in line (the Finder, if present, or a
  restart). Fine either way, as long as it does not crash.
- **a2min learns GS/OS's loading and memory.** It loads the same OMF file with
  `orcarun`'s Loader, and answers `NewHandle` and friends with `orcarun`'s
  Memory Manager (shared code, not a copy, if the layout allows). The
  scoreboard, every stress mode, the mutation runs, `checks.repl`, the
  front-end checks and `just bench` all run on that binary. Bank 0's ledger
  (`bank-gate`) is re-thought for a program whose globals GS/OS places: it
  must still catch growth and name the symbol.
- **Speed.** `just bench` before and after. A slowdown from variable bank
  bases is measured, explained and recorded (D29). If it is large, the
  builder looks for a cheaper form (for example, patching bank bytes at load).

### 5. The REPL on the emulated machine

- `just a2gs-repl` (exit 77 without the ROM) boots the disk, waits for the
  prompt, and types a session of Nix lines. These are a few from
  `checks.repl`'s session, at least one that uses the card's hashing, one
  derivation's `outPath`, and a `readFile` from the data folder. It compares
  what appears on the screen with the
  host's answers (D7), line by line. This is the finish line.
- Measured and written down: boot time to the prompt (emulated and wall
  time), and per-line time against a2min's cycles for the same line.

### 6. The documents

- **RUNNING.md, a new "Route 3 -- GS/OS in MAME"** (owner's request). It
  covers:
  - what is needed: the ROM file and its hashes, disk space, MAME's build
    time and memory;
  - the one manual step (`nix-store --add-fixed sha256 apple2gs.zip`), and
    what to do after a garbage collection;
  - `nix run .#a2gs`, the machine's flags, the harness's commands with
    examples, and where sessions and screenshots go;
  - troubleshooting: `LD_LIBRARY_PATH`, a missing ROM, MAME dying, the card
    not found.

  Route 1's paragraph that says to find your own romset stays true. The
  table at the top gains the route.
- **README.md**: the quick start gains one line pointing to Route 3.
- **SOURCES.md**: GS/OS 6.0.4's images (URL, hash); the ROM (hashes, no location).
- **DECISIONS.md**: a D34 for "the VM is a GS/OS application: memory from the
  Memory Manager, the same binary on a2min and MAME" and the ROM's
  `requireFile`. A D35 if the card discovery or the console warrants one.
- **The findings** (a new `docs/EMULATOR.md`, or a section in RUNNING.md, the
  builder's call):
  - what GS/OS granted (bank 0, banks, the stack);
  - what broke and why;
  - the card under GS/OS (discovery, interrupts, the `$Cxxx` slowdown in
    MAME against a2min's model);
  - boot and per-line times;
  - what the harness can and cannot do (the mouse, save states);
  - open questions the real machine will answer.
- **STATUS.md**: this round as a roadmap item, with long lists 6-8 parked
  behind it. The L4/L5/L7 rows and M3 updated when the REPL answers in MAME.

## Order

Each step ends with its gates passing and a commit to main (owner: work on main).

1. **The machine.** Build `.#mame-a2nix` (first time, long), the ROM's
   `requireFile`, GS/OS's images, the battery RAM and a first boot disk
   (GS/OS only, to the Finder), and `nix run .#a2gs start`. Done when the
   machine boots to the Finder with the card in its slot and the card's ID
   readable.
2. **The harness**: every command, self-tests, and the mouse proved. RUNNING.md
   Route 3, first version.
3. **The proof program** on the boot disk, launched instead of the Finder.
4. **The VM as a GS/OS application**, a2min loading it the same way, every
   gate green and `just bench` explained.
5. **The REPL in MAME**: `just a2gs-repl`, the findings, the rest of the documents.

## Left to the builder

- Which disk controller and image size boot most simply, or two 3.5" disks.
- How the battery-RAM image is made.
- The harness's language (Python, as `scripts/` is, is the natural fit),
  its file layout, and its command syntax in detail.
- The mouse technique.
- S16 or EXE; the minimum stack; how a2min finds the harness block.
- Whether the Loader-placed regions work, or `NewHandle` is needed
  (section 4, in that order).
- How the card is found under GS/OS (from the three in section 4).
- Whether the proof program is kept (as a harness self-test, say) or folded away.
- `docs/EMULATOR.md` or a RUNNING.md section for the findings.
