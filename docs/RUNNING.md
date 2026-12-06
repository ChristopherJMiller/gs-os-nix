# Running 65816 code against the card

Four routes, for four different jobs. Routes 0-2 need `nix develop`; route 3
needs Nix and Apple's ROM (`just a2gs ...` runs the harness from the flake;
its recipes that build or check disks, `a2gs-selftest`, `-proof` and
`-probe`, want the dev shell too: `nix develop -c just a2gs-proof`).

| Route | Command | ROMs? | Job |
|---|---|---|---|
| **0. Minimal harness** | `just m2` | **no** | The gating M2 check. Real binary, real RTL, no OS |
| 1. MAME debugger | `just m2-mame` | yes | Higher-fidelity confirmation |
| 2. ProDOS disk | `just disk` | yes | Interactive, and the route for L4+ |
| 3. GS/OS in MAME | `just a2gs start --window` | yes, by hand once | A whole IIgs: GS/OS 6.0.4, the card, a harness an agent can drive |

On route 0 the VM can be typed at, too: `just repl` (`a2min --repl`) reads
lines from standard input as GS/OS's console, and the VM compiles, runs and
prints each one itself (M3 in simulation, [COMPILER.md](COMPILER.md) "Stage 4").
`A2MIN_NO_STD=1 just repl` is the REPL as a IIgs with no shell runs it, on
`.CONSOLE`: the VM's own echo, Delete, Ctrl-D to end, CRs for line ends.
`a2min --run-nix <vm> <file.nix>` does the same for a file.

## Route 0 — minimal 65816 harness (the gating check)

```sh
just m2
```

`sim/a2min.cpp` is 16 MB of RAM, a slot decoder, and a 65816 interpreter (emulation
and native mode) wired directly to the Verilated card. It executes the **same binary** against the **same
RTL** as the other routes, with no ROM and no copyrighted material — so it runs in
`nix flake check` on any machine.

For the VM that binary is `cvm.omf`, the GS/OS application the IIgs runs (plan
2, D34): a2min launches it as GS/OS does -- the Loader orcarun has, a Memory
Manager, the GS/OS calls the VM makes, `DBR` `$00` at entry, `Quit` to end
(GSOS.md) -- so every gate runs the file MAME's disk carries. The M2 demo
below is a bare-metal program, loaded flat at `$2000`.

It exists because `apple2gs` will not start without all four of its ROMs, one of which
is only the character-generator font (`region="gfx1"`) that a headless run never
touches. See [DECISIONS.md](DECISIONS.md) D13.

It models the clocks that matter: 50 MHz card against a 2.8 MHz CPU, with `$Cxxx`
accesses stretched to 1.024 MHz.

**The card is clocked only while clocking it can change something.** Clocking
it 18 times per CPU cycle made a2min run at 0.4M simulated cycles per second,
7× slower than the machine it models. `perf` put essentially all of the time in
the Verilated model, which spends nearly every one of those cycles idle between
verbs. A Verilated model is deterministic, so once a full tick leaves every byte
of the model's state unchanged and writes nothing to the heap, every later tick
with the same inputs does the same. From then until the CPU next touches a card
register, cycles are counted, not simulated. This needs no knowledge of which
engines the RTL has, so it can't go stale as the RTL grows. foldlStrict at
`n` = 550 went from **84.7 s to 0.15 s** with byte-identical output.
`A2MIN_EXACT_CLOCK=1` simulates every cycle, and `just quiet-clock`
(`checks.quiet-clock`) runs every fixture and the M2 store
path both ways, requires identical output, then proves it can fail on a
deliberately broken copy.

It is **not** an Apple IIgs — no video, no ROM, no
soft switches, no interrupts — and unknown opcodes abort rather than being skipped,
because a skipped instruction would yield a wrong-but-plausible digest.

The 65816 model is itself under test, since the L4 VM runs on it:

```sh
just selftest          # 41 native-mode cases; expected values live in the harness
just mutation-a2min    # break the interpreter 20 ways, expect 20 catches
just bench-mul64-native # the ALU64 gate, measured in the mode the VM uses
```

The interpreter itself is `sim/cpu65816.h`, shared with `sim/orcarun.cpp` — the
harness that runs ORCA/C and the ORCA linker on this machine with no ROM and no
GS/OS ([TOOLCHAIN.md](TOOLCHAIN.md)). So the same 65816 model both compiles the
on-target C and runs it:

```sh
just orca-smoke        # compile, link and flatten target/tests/smoke.c; run it on a2min
orcabuild -o x.bin x.c # any C file, from the devShell
just orca-trace x.c    # the same compile with every OS/shell/Toolbox call printed
```

## What we are *not* doing

**The a2nix card is not the storage device.** That is the SmartPort storage card
rejected in [DECISIONS.md](DECISIONS.md) D1, and here it would also be circular: the
card would have to work in order to load the program that tests whether the card
works. Storage comes from MAME's own disk emulation, and the card stays a
compute/memory device.

## Route 1 — MAME debugger load (higher fidelity)

```sh
ROMPATH=/path/to/your/roms just m2-mame
```

MAME loads the raw binary straight into memory at `$2000` under debugger control, runs
it, and dumps the result. No OS, no disk image, no boot sequence — **M2 is a claim
about the card**, so involving ProDOS would add a dependency that can fail for reasons
unrelated to the thing under test.

This route buys fidelity that Route 0 cannot: a real 65816, the real FPI clock stretch,
real slot arbitration. It is worth running whenever you have a romset, but it is not
the gate, because it cannot run without one.

How the result gets out: the demo writes its 32 ASCII characters to `$0300` and a
status byte to `$0320`, *buffer first, status last*, so a reader that sees `$01` is
guaranteed to be looking at a complete answer. `scripts/run-m2.sh` compares that
against `tests/vectors/l1.txt` — which came from the real `nix` binary, not from
anything in this repo.

The headless variant is assembled with `-D NO_PRINT`, so printing is compiled out
entirely and the check never depends on the text screen or the monitor's state.

Moving parts:

| File | Role |
|---|---|
| `mame/debug/m2.txt` | debugger script: load, run, dump |
| `scripts/run-m2.sh` | drives MAME headlessly, compares against the vector |
| `just asm-headless` | builds `storepath_demo_headless.bin` |

## Route 2 — ProDOS disk image (interactive)

```sh
just disk
mame apple2gs -sl4 a2nix -flop3_5_1 target/build/a2nix.2mg \
    -autoboot_delay 4 -autoboot_command 'BRUN STOREPATH\n'
```

For watching the store path appear on a real text screen, and the route that matters
from L4 onward when there is an actual Nix binary to ship rather than a 400-byte demo.

`scripts/mkdisk.sh` builds the image with cadius. Two things to know:

- **cadius takes ProDOS type and auxtype from the filename**, as `NAME#TTAAAA`. The
  demo is staged as `STOREPATH#062000` — type `$06` (BIN), auxtype `$2000` (the load
  address). That auxtype must match `target/tests/apple2.cfg`, or `BRUN` loads to the
  wrong address and crashes.
- **cadius wants a sized volume string** (`800KB`, `32MB`); a bare block count is
  rejected.

The image holds no system files, so it is not bootable by itself. Either add
ProDOS/GS-OS yourself, or attach it alongside a system disk you already have.

## Route 3 — GS/OS in MAME (the whole machine)

An emulated Apple IIgs, built by Nix: MAME 0.289 with the card compiled in
(`.#mame-a2nix`), Apple's ROM, GS/OS 6.0.4's boot disk, and `a2gs`, the
harness that starts the machine and reads and drives it from the command line
([EMULATOR.md](EMULATOR.md) records what it has taught us). The design is
[the emulated IIgs](superpowers/specs/2026-12-03-emulated-iigs-design.md).

**What it needs.**

- Apple's ROM, `apple2gs.zip`, which you supply (see "ROMs" below): the one
  manual step, once.
- MAME's first build: about 11 minutes, run alone. `.#mame-a2nix` builds only
  the IIgs (`SOURCES=src/mame/apple/apple2gs.cpp`) with the card compiled in,
  and builds again after any change to the RTL. After that it comes from the
  store.
- About 1 GB of disk for MAME and its closure; each session copies its 800 KB
  boot disk.

**The one manual step.** Nix pins the ROM by its hash
(`nix/pkgs/apple2gs-roms.nix`, `requireFile`), so with your copy at hand:

```sh
nix-store --add-fixed sha256 apple2gs.zip
```

Keep the file: `nix-collect-garbage` can drop the store copy, and the same
command adds it back. Until it is there, `nix build .#a2gs` stops with a
message saying the above, and `just a2gs-boot` exits 77 (skipped).

**Running it.**

```sh
nix run .#a2gs -- start --window     # a window at real speed; boots to the Finder
just a2gs-boot                       # headless: boot, read the card's ID, screenshot
just a2gs-selftest                   # the harness against a live machine
just a2gs-proof                      # a program of ours run by GS/OS at boot, on the card
just a2gs-probe                      # what GS/OS gives a program, and the boot disk's room
just a2gs-repl-boot                  # the IIgs boots into our REPL; the launcher's refusals
just a2gs-repl                       # our REPL, a session of lines, each answer the host's, the card's work a2min's; then with no card
```

Headless (the default) runs unthrottled, about 10x real time: 100 emulated
seconds, enough to boot to the Finder, take about 11 seconds. Every command
after `start` talks to the session started last (`--name` picks another: a
name, of letters, digits, `.`, `_` and `-`, never a path):

| Command | Does |
|---|---|
| `a2gs start [--ram 8M] [--card-slot 4 \| --no-card] [--disk D]... [--window] [--keep]` | start a machine; the first disk in `flop3` (3.5"), a second in `flop4`. The card goes in slot 4, the one slot with battery RAM that sets it to Your Card (`tools/a2gs/bram/README`); another slot is refused. A machine that does not answer within 60 s is stopped, not left running |
| `a2gs peek ADDR [LEN]` / `poke ADDR HEX` | read or write memory, 24-bit addresses (`0xE0C0C1`) |
| `a2gs sleep SECONDS` | run that many emulated seconds |
| `a2gs shot FILE [--raw]` | a screenshot, PNG |
| `a2gs status` / `log [-n N]` / `stop` | how it was started and its emulated time; MAME's log; stop (a name with no session is refused) |
| `a2gs type TEXT` | type through MAME's natural keyboard: `\r` (or `\n`) is Return, `\t` Tab, `\e` Esc, `\\` a backslash. `a2gs type '{ a = 1; }\r'`. Prints the emulated time once all is typed |
| `a2gs key CHORD...` | press keys, in turn: `a2gs key Ctrl+OpenApple+Esc`, `a2gs key Down Down Return`. Names: `Return Esc Tab Delete Space Left Right Up Down Ctrl OpenApple Option Shift Reset`, letters, digits |
| `a2gs text [--raw]` | the text screen, decoded (40 or 80 columns, MouseText as `░`); in a graphics mode it fails, saying which, unless `--raw` |
| `a2gs wait-text REGEX [--timeout S] [--wall-cap S]` | wait until the regex matches the text screen (rows joined by newlines, each without its trailing blanks, as `a2gs text` prints it), and print the emulated time of the screen that matched; `--timeout` is emulated seconds (60), the wall-clock cap 30 + 2 x that. A failure prints the screen |
| `a2gs wait-mode MODE [--timeout S] [--wall-cap S]` | wait until the display is in MODE -- `text40`, `text80`, `shr` (super hi-res) or `graphics` -- and print the emulated time; a failure prints the mode and the text page. After our REPL quits, GS/OS's Program Launcher takes the display in `shr` |
| `a2gs run SCRIPT [--out DIR]` | run a script (below); `transcript.txt` and `$OUT` in DIR |
| `a2gs save NAME` / `load NAME` | a MAME save state in the session's `sta/` |
| `a2gs ports` | MAME's input fields, for `keys.py`'s table |
| `a2gs card [--want NAME=N]...` | the program's accesses to the card's registers since the start (or the last `load`), and each verb it wrote to `CMD`, by CARD-ISA.md's name, in order of first use: `card: 4397 accesses; GEOMETRY 1, HASH_INIT 1, HASH_PUSH 1, HASH_FINAL 1`. The harness's own `peek` and `poke` do not count. With `--no-card` slot 4 is watched all the same, so a program that never touched it reads `card: 0 accesses; none`. `--want HASH_PUSH=1` (a verb, `$xx`, or `accesses`) fails unless the count is so |
| `a2gs mouse move X Y` / `click [X Y]` | the mouse, in pixels of the 640 x 200 super hi-res screen: `a2gs mouse click 568 31` |
| `a2gs mouse down [X Y]` / `up [X Y]` / `drag X1 Y1 X2 Y2` | the button held, moving with it held, released: `a2gs mouse down 330 5` opens the Finder's Special menu, `a2gs mouse up 360 18` chooses its first item |
| `a2gs mouse calibrate` | measure counts per pixel from two screenshots, into the session |

A session lives in `$A2GS_ROOT/<name>/` (default
`${XDG_RUNTIME_DIR:-/tmp}/a2gs`): its pid, MAME's log, a writable copy of each
disk named by its drive (`disk/flop3.po`, `disk/flop4.po`), and MAME's
`nvram`/`cfg`/`snap` directories, so each session starts from what Nix built,
not from what the last one left. `--keep` reuses them. `start` deletes a
stale session's directory and starts over, but refuses one holding anything
a2gs did not make.
`mkA2gsDisk` (`nix/lib/mkA2gsDisk.nix`) builds a boot disk with our program
as `/System.Disk/System/Start` in place of the Finder, and `CARD.SLOT` beside
it; `a2gs start` holds the machine's card slot to that file.

A command that cannot do what it was asked exits 1 and says what it saw: the
screen, the emulated time, MAME's log when MAME has died. Output goes to
standard output; failures to standard error.

**Scripts.** `a2gs run` takes a file of commands, one a line, shell-quoted,
`#` for comments, with no `a2gs` and no `--name`. Besides every command
above:

- `expect-peek ADDR HEX`: the bytes at ADDR are HEX;
- `expect-shot-differs A B X Y W H FRACTION`: at least FRACTION of the pixels
  in the rectangle X Y W H of the screen differ between shots A and B;
- `expect-fail COMMAND...`: COMMAND must fail (any of the above too);
- `sleep SECONDS`, emulated.

`$OUT` is the output directory. The script stops at the first failing line
and names it. `tools/a2gs/selftest.a2gs` is the example `just a2gs-selftest`
runs: the banner read as text, the card's ID, the Finder, its Special menu
opened by the mouse and an icon dragged, the Desk Accessories menu by keys, a
save state brought back, and waits that must fail.

**A program of ours.** `just a2gs-proof` builds `target/a2gs/proof.c` with
ORCA/C into a GS/OS load file (`.#a2gs-proof`), puts it on a copy of the
boot disk as `Start` in the Finder's place (`.#a2gs-disk-proof`, by
`mkA2gsDisk`), and runs `tests/a2gs/proof.a2gs` on it: the program writes to
`.CONSOLE`, hashes `abc` on the card (the host's digest), and echoes a typed
line. Then `tests/a2gs/proof-nocard.a2gs` with no card. Transcripts and
screenshots go to `target/build/a2gs-proof/`; a run takes about 21 s.
[EMULATOR.md](EMULATOR.md) has what it found.

**The REPL** (plan 2). Two disks: `.#a2gs-disk-repl`, the release's
`System.Disk` with `Start` replaced by a launcher (`target/a2gs/launch.c`),
and `.#a2gs-disk-vm`, a volume `A2NIX` holding the VM's load file as `CVM`
(the same `cvm.omf` every route-0 gate runs) and `Data/HELLO.TXT`. GS/OS
boots the first, the launcher quits to `/A2NIX/CVM`, and the VM opens
`.CONSOLE` and prints `a2nix REPL: 20480 bytes of C stack`, then `nix> `:
about 45 emulated seconds after power-on. It needs 2 MB of RAM (`a2gs
start`'s default is 8M): the VM's code and nine whole banks of 64 KB, 896 KB
counted as the launcher counts it, beside GS/OS. To type at it yourself:

```sh
nix run .#a2gs -- start --window \
    --disk "$(nix build .#a2gs-disk-repl --no-link --print-out-paths)/boot.po" \
    --disk "$(nix build .#a2gs-disk-vm --no-link --print-out-paths)/volume.po"
```

Type a Nix expression and Return: `1 + 2`, `builtins.hashString "sha256"
"abc"` (on the card), `builtins.readFile /A2NIX/Data/hello.txt` (through
GS/OS). Delete (or Left, a Ctrl-H) erases a character, back across the
80-column wrap too; a line may run past 80 columns; the other arrows, Esc
and the control keys do nothing, and Tab is a space; each line is its own
evaluation, as `nix-instantiate --eval --strict -E`. Ctrl-D on an empty
line quits to GS/OS's Program Launcher. `just a2gs-repl` types
`tests/a2gs/repl.txt` and compares each answer with the host's
(`tests/a2gs/repl.exp`; `--update` writes it from `nix-instantiate`, and
`--session FILE` types another; `<<Delete>>`, `<<Up>>` or any `a2gs key`
name in a line presses that key there), printing each line's emulated
seconds beside a2min's cycles for it and the card's work on it (`a2gs
card`: the verbs the VM wrote to `CMD`, which must be a2min's for the same
line), then presses Ctrl-D and waits for the Program Launcher; then types the
session again on a machine with no card -- each answer a2min's with no card:
the host's, or `E_NOMEM` for the lines `tests/a2gs/repl.heap` lists as
needing the card's heap, and only those; slot 4 never touched -- and prints
each line's time with the card and without; `just a2gs-repl-boot` boots it
with the card and without, and the launcher's three refusals: no volume, no
file, too little memory.

- *"a2nix: cannot launch /A2NIX/CVM: error $0045"*: no volume `A2NIX` in the
  second drive -- start with both disks; `$0046`: the volume has no `CVM`.
  (The launcher asks before it quits: a QuitGS to a missing volume would
  have GS/OS ask for the disk instead.)
- *"a2nix: the VM needs 896 KB of memory, and 863 KB are free"*: a machine
  with too little RAM, here 1 MB (`--ram 1M`); start with 2M or more. A key
  quits to the Program Launcher.
- *No banner, the Finder or a dialog*: the first disk is not
  `.#a2gs-disk-repl`.
- *"The video driver did not add any displays"*: an older `a2gs`, headless
  under a locked screen; this one gives MAME SDL's dummy video headless.
- *An answer `error: E_NOMEM`* where the host answers: the VM's limits, the
  same as on a2min (EMULATOR.md "Our REPL answers": 270 levels of non-tail
  recursion, a chain of 16 derivations).

**The mouse.** Coordinates are pixels of the 640 x 200 super hi-res screen,
(0, 0) at the top left, whatever the shot's size (`a2gs shot` is 704 x 462:
the screen starts 32 pixels in and 32 down, each row twice). A move goes
home first, the cursor pinned at the top left, then steps there, so it lands
where it is told whatever the cursor did before. `down`, `up` and `drag`
move with the button held from where the last mouse command left the
cursor; a `load` forgets where that is. A GS/OS menu stays open only while
the button is down: `click` on a menu's title opens and closes it, so to
see a menu, `mouse down` on the title and take the shot; to choose an item,
`mouse up` over it. Under the Finder, one count is one pixel on both axes;
`mouse calibrate` measures it for another program and keeps it in the
session's `machine.json`.

**Save states.** MAME's IIgs saves and loads, but the card's MAME device
saves none of its state, so `save` refuses ("card used since boot") once
anything but the harness has touched the card's registers. A state of the
booted desktop saves (the self-test's `save menu`); a state cannot carry a
program that has used the card. States belong to their
session: `start --keep` reuses one.

**Slot 4 must be "Your Card".** The IIgs sends slot 4's I/O to the card only
when the Control Panel sets the slot to Your Card (bit 4 of `$C02D`); out of
the box it is the mouse port, and the card's registers read the floating bus.
With the card in slot 4, a session starts from battery RAM with that setting
(`tools/a2gs/bram/`, made with the Control Panel through `a2gs key`);
[EMULATOR.md](EMULATOR.md) has the detail.

**The trap.** A login that sets `LD_LIBRARY_PATH` (here, to a host `alsa-lib`
built for a newer glibc) kills MAME at start with `GLIBC_2.43 not found`.
`a2gs` starts MAME with `LD_LIBRARY_PATH` unset; anything else that runs
`mame` should too (`env -u LD_LIBRARY_PATH`).

## ROMs

The `apple2gs` ROM is copyrighted and not redistributable, so it is **user-supplied**:
this repository neither ships one nor says where to find one. Dump your own, or use a
set you already have. Route 3 takes it from the Nix store, pinned by hash and added
by hand (above); routes 1 and 2 take its directory **explicitly** as `ROMPATH` --
there is no default location. `scripts/run-m2.sh` exits **77 (skipped)** rather than failing
when `ROMPATH` is unset or the set is incomplete, so CI stays honest about the
difference between "broken" and "cannot be tested here". The table below is how to
check a set: MAME verifies each file by CRC.

MAME 0.289 wants four files in `<rompath>/apple2gs.zip`:

| File | Size | CRC32 | Region |
|---|---:|---|---|
| `341-0728` | 131072 | `8d410067` | maincpu |
| `341-0748` | 131072 | `18190283` | maincpu |
| `341s0632-2.bin` | 4096 | `e1c11fb0` | adbmicro |
| `344s0047.bin` | 16384 | `2d541944` | **gfx1** (font) |

⚠️ **Sets made for MAME 0.278 and earlier** carry the superseded `megaii.chr`
(CRC `ef0bfc11`) in the `gfx1` slot rather than the later real dump `344s0047.bin`.
So a complete 0.278 set does **not** satisfy 0.289 — verify with
`mame -rompath <dir> -verifyroms apple2gs`.

Two ways round it if you want Route 1 without hunting for a newer dump: pin MAME to a
version matching your romset (the a2bus API differs — 0.281 and earlier use
`bus_reset()` rather than `reset_from_bus()`, and a non-const `take_c800()`), or patch
the `gfx1` `ROM_LOAD` to `ROM_LOAD_OPTIONAL` in our MAME override, since a headless run
never renders a glyph. Neither is needed for the gate.

GS/OS 6.0.x disk images are freely available and unrestricted. Route 3 fetches
6.0.4's `System.Disk.po` by hash ([SOURCES.md](SOURCES.md)).

## A trap worth knowing

Scripts here prefix their environment variables (`A2_BIN`, `A2_VOLSIZE`, …). nixpkgs'
stdenv exports `SIZE`, `AR`, `NM`, `STRIP` and friends as binutils tool names, so a
plain `SIZE=${SIZE:-800KB}` silently inherits `"size"` inside `nix develop`.
