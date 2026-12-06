# The emulated IIgs: what it has taught us

What running on a whole emulated Apple IIgs has shown: GS/OS 6.0.4 in MAME
0.289, with the card (RUNNING.md, Route 3; the design is
[the emulated IIgs](superpowers/specs/2026-12-03-emulated-iigs-design.md),
whose "Found while designing" has the spike that came first). Each finding is
dated and says how it was measured. When the real machine disagrees, it wins,
and the entry says so.

## Findings

### The machine (2026-12-03)

- **MAME with the card, the IIgs only.** `.#mame-a2nix` is MAME 0.289 built
  with `SOURCES=src/mame/apple/apple2gs.cpp` (Chris, 2026-12-03): MAME's
  `makedep.py` follows the driver's includes to the CPUs, buses and devices
  it needs, the a2bus slot cards (ours among them) included, and compiles
  1,838 files rather than every machine MAME emulates. With the Verilated
  card first, it built in 681 s (11 minutes, 14 jobs, on a 16-thread
  machine), and builds again in that time after any change to the RTL or
  `mame/a2nix.cpp`. The full build would have taken hours. The binary offers
  the card in all seven slots (`-listslots apple2gs`), knows only the IIgs
  and its prototypes, and `-verifyroms apple2gs` passes. `mame/a2nix.cpp`
  compiled against 0.289 unchanged. Its log says "Driver apple2gs ... is
  listed as compatible with nonexistent driver apple2": the Apple II it
  names is not in this build; harmless.
- **The ROM in the store.** This nixpkgs's `requireFile` marks its file
  unfree, so `apple2gs.zip` joins `orcac` in the flake's
  `allowUnfreePredicate`. With the ROM deleted from the store (`nix store
  delete` of it and the two paths that refer to it), `just a2gs-boot` exits
  77 and prints the message, with the add command; `nix-store --add-fixed
  sha256 apple2gs.zip` brought it back.
- **The boot disk.** `mkA2gsDisk` edits a copy of 6.0.4's `System.Disk.po`
  with cadius in a second or two. Its catalog shows the Finder as `Start`,
  `S16+` (it has a resource fork), aux `$DB03`.
- **Booting.** Headless and unthrottled, GS/OS reaches the Finder, with
  `System.Disk` on the desktop, within 100 emulated seconds (the design's
  spike saw it at 90): about 11 s of wall time with the card, MAME running
  at 9.5 to 11.4 times real speed (its own "Average speed" line). Stock MAME
  without the card ran at 11.3x. `just a2gs-boot` takes about 30 s in all,
  most of it Nix evaluating the flake twice.
- **The card under GS/OS: slot 4 must be "Your Card".** After boot,
  `$E0C0C1` read the floating bus (`$E1`, `$60`), card or not. MAME's IIgs
  (`apple2gs.cpp`, `c080_r`) sends a slot's I/O, `$C0n0-$C0nF`, to its card
  only when that slot's bit in `$C02D` is set: the Control Panel's "Your
  Card", kept in battery RAM. Out of the box `$C02D` is `$80` (slot 7 only),
  so slot 4 is the internal mouse port. With bit 4 set (`$90`), `$E0C0C1`
  reads `$A2`, the card's ID. A real IIgs will want the same setting, made the
  same way (Control Panel, Slots); whether its hardware also gates `$C0nX` by
  it is for the real machine to answer. `just a2gs-boot` reports the setting
  it finds, then sets the bit, so it tests the card.
- **The battery RAM fixture.** The Control Panel, driven by `a2gs key`, set
  slot 4 to Your Card; MAME wrote the battery RAM out at `stop`
  (`nvram/apple2gs/rtc`, 256 bytes). Against the default it differs in byte
  `$24` (0 to 1) and the checksum, `$FC-$FF`. It is
  `tools/a2gs/bram/slot4-card.rtc` (its README says how it was made), and
  every session with the card in slot 4 starts from it: `$C02D` is `$90` from
  the boot banner on, the card reads `$A2`, and the Finder comes up as
  before. A program on the disk finds the card as it would on a configured
  machine.

### The harness: keys, the screen, save states (2026-12-03)

- **The keyboard is ADB.** MAME 0.289's IIgs has the Mac ADB keyboard,
  ports `:macadb:KEY0`-`KEY7`; a letter's field is named `a  A` (plain, two
  spaces, shifted), and one field is `;  :`, so a field is named by its port
  and its name with a tab between. Return is `KEY2`; Esc, Tab, the arrows,
  Control, `Command / Open Apple`, `Option / Solid Apple`, Shift and
  `Backspace` (the IIgs DELETE key) are `KEY3`; `Reset / Power` is `KEY5`.
  `tools/a2gs/tests/ports-0.289.txt` is the listing; a test holds `keys.py`
  to it.
- **A chord's modifiers must go down first.** With Ctrl, Open Apple and Esc
  set in the same frame, the IIgs saw Esc alone (`$C000` read `$1B`) and no
  menu opened. `press` now puts a chord's keys down two frames apart, in
  order, holds them six frames, and answers eight frames after the release.
- **Keys can be lost while a screen draws.** Five Downs sent as the Control
  Panel opened moved the cursor four times. A key per command with a short
  `sleep` between, or a `wait-text` for the screen first, is reliable; the
  Control Panel's keyboard buffering is off by default.
- **The Desk Accessories menu is the text-mode check.** Ctrl+OpenApple+Esc
  over the Finder switches to 40-column text: `Desk Accessories`, `Control
  Panel`, `Alternate Display Mode`, `Quit`, framed in MouseText (`text`
  shows it as `░`). Esc does not leave it in this ROM; Quit does.
- **Text and natural keyboard.** The boot banner (`Apple IIgs`, `ROM
  Version  3`) reads as text for the first few seconds; then GS/OS's boot is
  super hi-res and `text` says so. `type` posts through MAME's natural
  keyboard and answers when the posting is done; `$C000` showed `a` and `b`
  as typed.
- **Save states.** MAME's IIgs saves and loads (`sta/apple2gs/NAME.sta`,
  ~330 KB). The self-test saves with the menu open, quits it, loads, and the
  menu is back, the emulated time rolled back with it. A `load` of a missing
  state was answered as if done and the machine rebooted, so `a2gs load`
  checks the file first. Saving was allowed after the ROM, GS/OS and the
  Finder had run: by the read and write taps on the card's registers, none
  of them touched it (the taps themselves are proved by plan task 4's
  program, which does).
- **Speed.** `just a2gs-selftest`: about 64 s with the mouse, 30 of them `test_live.py`'s
  three machines.

### The mouse (2026-12-03)

- **The technique.** MAME 0.289's IIgs has the ADB mouse of `macadb.cpp`:
  ports `:macadb:MOUSE0` (`Mouse Button 0`, `Mouse Button 1`), `MOUSE1`
  (`Mouse X`), `MOUSE2` (`Mouse Y`). Each axis is an 8-bit value, and at each
  poll the mouse reports the change since the last, so the harness moves the
  mouse by setting the axes with Lua's `field:set_value` and holds each value
  for a poll. Three things in `macadb.cpp` shape how:
  - the report is 7 bits signed, so a step is at most 63 counts;
  - a change of more than 128 it takes for a wrap, but moves the same way,
    a little: 255 to 0 is -1, 0 to 255 is +1. A move of many steps turns the
    axis over at an end and owes that count to the next step;
  - a report equal to the one before it is not sent, so steps of the same
    size need a poll with no change between them. Each step is held two
    frames (`MOUSE_HOLD`).
- **Linear to the limit.** Under the Finder, from home (the cursor pinned at
  the top left by a move of -4000, -4000), moves of 60, 40 counts in steps
  of 1, 8 and 30, and of 126, 63 in steps of 63, held one frame or two, all
  put the cursor's tip exactly that many pixels from the corner; so did 500,
  150 in steps of 8 (the axis turned over twice) and moves back. No
  acceleration up to 63 counts a step, the most a report holds:
  `MOUSE_STEP` is 63. One count is one pixel on both axes of the 640 x 200
  screen, and `mouse calibrate` measures `1 1`.
- **Where the screen is.** In MAME's raw snapshot (704 x 231) the super
  hi-res screen is x 32-671, y 16-215, one pixel per pixel (`SHR_ORIGIN`,
  `SHR_SCALE`); the border is (34, 34, 255). `a2gs shot` doubles the rows.
- **The cursor** is a black arrow outlined in white, its tip the hot spot;
  the Finder's desktop is vertical stripes two pixels apart, so where the
  outline is white on white it is invisible. Calibration finds the cursor as
  what changed against a shot with it at home, at two moves an even number
  of counts apart, so the stripes fall the same way under both.
- **Menus are not sticky.** A press and release on the Special menu's title
  (x 301-353, the title at 330, 5) left the screen as it was; with the
  button held, the menu is down (Clean Up, Empty Trash, Preferences..., Icon
  Info..., Shut Down; 54% of the pixels under the title change). Releasing
  over Clean Up (360, 18) chose it. Hence `mouse down` and `mouse up`, and a
  drag is the two: System.Disk dragged from (568, 31) to (400, 120) moved
  there.
- **Screenshots.** MAME's IIgs snapshot is 704 x 231: every line once.
  `a2gs shot` doubles it vertically (nearest neighbour) to 704 x 462, the
  shape of the screen; `--raw` keeps MAME's.
- **MAME's warning** "-video none doesn't make much sense without
  -seconds_to_run" is harmless: `a2gs` ends the run with `stop`.

### A program of ours under GS/OS (2026-12-03)

`target/a2gs/proof.c` (`just a2gs-proof`), an ORCA/C program on GS/OS's
class-1 calls alone, runs at boot in the Finder's place: it opens
`.CONSOLE`, reads `CARD.SLOT`, finds the card, hashes `abc` on it, echoes a
line, says `bye` and quits. Its two scripts pass, with the card and without.

- **`.CONSOLE` without a shell.** It opens (`OpenGS`, read and write) with no
  shell or Text Tools set up, and writes in 80 columns; a Return starts a
  new line. But it writes to the text page and leaves the display as GS/OS's
  boot left it, super hi-res (`$C029` = `$C1`): the first run's text was in
  memory, not on the screen. The program turns super hi-res off itself
  (`$C029` bit 7 clear, a write to `$C051`). A line is read with `ReadGS` a
  character at a time up to a Return: each key comes as it is typed, not
  echoed. `{ a = [ 1 "x;y" ]; b = ./c~d\e; }`, typed through MAME's natural
  keyboard, came back exact.
- **The card under GS/OS.** A GS/OS program runs with its own data bank, so
  the VM's absolute `LDA $C080,X` would read its own memory: the program
  reaches the card by long addressing, `LDA $E0C080,X` (`BF 80 C0 E0`, checked
  in the load file), 8 bits at a time. The card answered `$A2` in slot 4, and
  `HASH_INIT`, `HASH_PUSH`, three bytes through `DATA`, `HASH_FINAL` and 32
  bytes of `P0` gave `ba7816bf...f20015ad`, the host's `sha256sum` of `abc`,
  with interrupts on throughout (GS/OS's, untouched). Without the card
  (`--no-card`, and no battery RAM fixture) `$E0C0C1` is not `$A2`: "no card
  in slot 4", then `bye`.
- **Save states refuse a used card.** After the hash, `a2gs save` answers
  "card used since boot", as it should. It first did not: the harness kept
  its taps on the card's registers in a Lua local, which Lua collected, and
  MAME removes a tap with its object; they live in a global now. The booted
  Finder still saves: GS/OS and the Finder never touch the card's registers.
- **`QuitGS` from `Start`**, with no program to return to, leaves the
  program's text on the screen for a few seconds, then brings up the
  "System 6 Program Launcher" (super hi-res, "Select the application you'd
  like to use"), within 10 emulated seconds.
- **Boot time.** The program's first line is on the screen 30.5 emulated
  seconds after power-on, 9.6 s of wall time headless: a third of the
  Finder's 90-100, which loads far more. `just a2gs-proof`, both runs, takes
  about 21 s of wall time after its builds.
- **Room on the disk.** `System.Disk.po` is 1,600 blocks (800 KB). With the
  Finder as `Start` 97 are free (48.5 KB); with the proof (13 blocks) in its
  place, 454 (227 KB). (Superseded by "For plan 2" below: the VM's load
  file, 275,102 bytes, needs 520 blocks, which a boot disk trimmed further
  has by the count, though cadius wrote it short there.)

### For plan 2 (2026-12-03)

Measured by `just a2gs-probe`: `target/a2gs/probe.c` run at boot as `Start`
on the emulated IIgs (8 MB: `TotalMem` 8,519,680, `FreeMem` 8,173,744,
`MaxBlock` 7,935,020), and the boot disk's room measured with cadius.

- **Bank 0.** The largest block the Memory Manager grants there is
  **33,024 bytes** (`$8100`): a binary search of `NewHandle`, fixed, locked,
  `attrBank` at `$000000`, not crossing a bank. The design's 20 KB C stack
  fits in it, with about 12 KB besides. The probe's load file has no
  direct-page/stack segment, so the default one GS/OS gives a program was
  already allocated: a VM that brings its own stack segment frees that one.
- **A whole bank.** `NewHandle` of 64 KB that may not cross a bank is
  granted, at `$060000`: bank-aligned, as it must be.
- **The Loader honours a bank-aligned zero-filled segment.** A 64 KB
  uninitialised array alone in its load segment, the segment marked `ALIGN`
  and `BANKSIZE` `$10000`, was loaded at `$050000`. `ALIGN` alone is honoured
  too: the segment starts a bank. A `BANKSIZE` of `$10000` on a segment
  longer than 64 KB cannot be met, and GS/OS stops the launch: "Sorry,
  system error $0201 occurred while trying to run the next application"
  (the Memory Manager's "unable to allocate block").
- **How to make one with ORCA.** ORCA/C puts every static array and struct
  in one segment, `~ARRAYS`; the first try had a 17-byte table before the
  array and a 257-byte struct after it, $10112 bytes in all. A segment to
  align must hold one thing. By default the linker writes an
  `~ExpressLoad` segment and stores the zero fill as 64 KB of zeros in the
  file; with its `-X` (`orcalink -X`) the fill is one record ($4B bytes on
  disk), and no ExpressLoad table contradicts a header edited after the
  link. ORCA sets no alignment: `scripts/omf-align.py` sets `ALIGN` and
  `BANKSIZE` of one segment, as `.#a2gs-probe` does.
- **The boot disk's room.** `System.Disk.po` is 1,600 blocks: 99 free as
  released, 470 without the Finder, 550 without `BASIC.System`, `Icons` and
  `CDevs` as well. The VM's load file today (`target/build/cvm.omf`,
  275,102 bytes) takes 520 blocks (516 of data, 22 all-zero blocks left
  unallocated as ProDOS allows, and 4 index blocks; written to an empty
  volume). So it fits by the count, with 30 to spare.
- **But cadius wrote it short.** On that trimmed disk, cadius 1.4.5's
  `ADDFILE` allocated 404 blocks, listed the file at its full size and 516
  blocks, and reported nothing; read back, it differs from byte 216,066
  (block 422) on. On an empty volume it writes all 520. A file cadius adds
  is now always read back: `mkA2gsDisk` compares each one and fails the
  build, and `just a2gs-probe` reports the comparison. For the VM, plan 2
  can put it on a disk of its own (`a2gs start --disk boot --disk vm`, an
  empty 800 KB volume in `flop4`), or build the boot volume fresh rather
  than by deleting from the release's.

### The IIgs boots into our REPL (2026-12-05)

`just a2gs-repl-boot` (plan 2, Task 9): GS/OS 6.0.4 boots `.#a2gs-disk-repl`,
the release's `System.Disk` with `Start` replaced by `target/a2gs/launch.c`,
which `QuitGS`es to `/A2NIX/CVM` -- the VM's load file, `cvm.omf`, the very
file every route-0 gate runs, on `.#a2gs-disk-vm`, a fresh 800 KB volume
(`nix/lib/mkA2gsVolume.nix`) in the second drive. With the card in slot 4,
and again with none (the hash on the CPU), the VM opens `.CONSOLE` and
answers `1 + 2` and `builtins.hashString "sha256" "abc"` as the host does;
Ctrl-D quits it, and GS/OS puts up its System 6 Program Launcher.

- **To the banner**: 45.5 emulated seconds after power-on, 6.8 s of wall
  time headless (`-nothrottle`). The proof program's first line came at
  30.5: most of the difference is GS/OS reading the VM's 533 blocks from
  the second floppy. The whole case, boot to Ctrl-D, is ~8 s of wall time.
- **What GS/OS granted**: `a2nix REPL: 20480 bytes of C stack` -- the whole
  `STACK_WANT`, from the 33 KB of bank 0 the Memory Manager has free; the
  nine regions and the load file's thirteen segments from the 8 MB
  machine's other banks, wherever it chose. The VM's own a2min model of
  GS/OS -- the launch's DBR `$00`, the Memory Manager, `.CONSOLE` with no
  shell, the Your Card slot -- held: nothing the VM does needed changing
  between a2min and MAME.
- **A `QuitGS` to a pathname never fails to its caller.** GS/OS owns any
  failure once it has the pathname: with no volume in the drive it asks
  for one ("Please insert the disk: A2NIX", Cancel or OK; Esc does not
  dismiss it), and with no file it says "Sorry, system error $0046 occurred
  while trying to run the next application", offering to return to the
  launching application -- the launcher, which would quit to it again. So
  `launch.c` asks `GetFileInfo` first, and says why on `.CONSOLE`:
  `error $0045` (no volume) and `error $0046` (no file) are the two cases
  the script runs.
- **The harness, twice.** MAME headless (`-video none`) still had SDL open
  the desktop's display, and with a locked screen it had none to give: MAME
  exited at start ("The video driver did not add any displays") -- plan 1's
  proof too. A headless session now runs SDL's dummy video driver. And
  `wait-text` matched the raw rows, 80 columns with their trailing blanks,
  so `(?m)^3$` never matched a `3` alone on its line, though the failure
  printed the rows stripped; it matches the screen as `a2gs text` prints it.

### Our REPL answers (2026-12-05)

`just a2gs-repl` (`scripts/a2gs-repl.py`, plan 2, Task 10) boots Task 9's two
disks, waits for the banner, types each line of `tests/a2gs/repl.txt` with a
Return, waits for the next prompt, and compares the answer -- its rows
joined, a long one wraps at 80 columns -- with the host's
(`tests/a2gs/repl.exp`, `nix-instantiate --eval --strict -E`). All seventeen
lines answer as the host does: arithmetic, strings, sets, `let`, `map`,
`toJSON`, `tryEval`, SHA-256 on the card, a derivation's `outPath`, a file
read through GS/OS from `/A2NIX/Data`, a recursion 200 deep, a 3,000-element
`genList` that collects and promotes to the card (7 collections, 122 KB
promoted, 194,068 card accesses on a2min), an 84-character line whose
answer wraps, a line typed past column 80 and erased back across the wrap
with four Deletes (GS/OS's console driver takes a backspace at column 0 to
column 79 of the row above, so the screen and the VM's line agree), and
`2 * 3 + 1` typed among Up, Right, Esc, Down and a Tab, which the VM drops
(Tab a space; plan 2's final review), and two lines where the card's work
shows ("The card's work, line by line", below). Then Ctrl-D, and the display goes to
super hi-res for GS/OS's Program Launcher (`a2gs wait-mode shr`: a hung VM,
the monitor and GS/OS's system death stay in text). A wrong answer planted
in a copy of the `.exp` fails the run, naming its line.

- **Boot to prompt**: 43.8 to 45.7 emulated seconds over seven boots, 6.8 s
  of wall time headless.
- **Where GS/OS put it** (the harness block found in memory by its
  signature, `a2gs peek` over banks `$02-$7F`): the main segment in bank 4
  (the block at `$0446B4`), the nine regions in banks `$09-$11`, the C stack
  `$1800-$67FF` -- all 20,480 bytes of `STACK_WANT`, from bank 0's free 33
  KB. a2min puts them at `$02xxxx`, `$07-$0F` and `$7000-$BFFF`: other
  places, the same answers, which is what the Memory Manager's globals are
  for (D34).
- **MAME against a2min, a line at a time** (the run's table; a2min's cycles
  at 2.8 MHz):

  | Line | MAME s | a2min s | a2min cycles |
  |---|---:|---:|---:|
  | `(derivation { ... }).outPath` | 1.72 | 1.84 | 5,138,684 |
  | `... f 200` (recursion) | 1.27 | 1.22 | 3,410,864 |
  | `builtins.length (builtins.genList ... 3000)` | 11.58 | 11.34 | 31,745,999 |
  | `count 270` (below) | 1.42 | 1.49 | 4,183,409 |
  | a 16-derivation chain (below) | 6.60 | 6.64 | 18,587,133 |

  Where a line takes longer than the measurement's floor, MAME's IIgs runs
  the VM as fast as a2min's cycle model says, to within 6%: 0.94 to 1.02.
  The floor is ~1.2 emulated seconds -- the driver's wait is a fresh `a2gs`
  process, ~0.1 s of wall time at MAME's ~12x -- so the short lines (a2min:
  0.24 to 0.5 s) all read about 1.2 and say nothing about speed.
- **The `$Cxxx` slowdown** is not resolved by this: the genList line's
  194,068 card accesses are ~1% of its time at a2min's 1.024 MHz stretch,
  under what a 2% agreement can see. MAME's own slot timing against
  a2min's stays open (below).
- **As deep on MAME as on a2min**: `eval-okay-deep-nesting`'s non-tail
  recursion, typed as `let count = n: if n == 0 then 0 else 1 + count (n -
  1); in count N`, holds 270 levels and is `E_NOMEM` at 271 on both;
  `eval-okay-derivation-chain`'s chain of derivations holds 16 and is
  `E_NOMEM` at 17 on both. GS/OS's interrupts, which take the VM's stack,
  cost it no level: they fit in the 1 KB margin.
- **The card under GS/OS**: found through `$C02D` (the battery RAM's Your
  Card slots), reached at `$E0C0nX`, with GS/OS's VBL and ADB interrupts on
  throughout; every answer as on a2min, the card's hash and promotions
  included, and with no card the CPU's answers (Task 9); the card's work
  counted line by line since (below).
- **What broke on the way, and why**: nothing in the VM between a2min and
  MAME. What broke was ours around it: the launcher's error path (a QuitGS
  to a pathname never fails to its caller), the harness under a locked
  screen (SDL's video), and `wait-text`'s trailing blanks -- "The IIgs
  boots into our REPL" above; the measurement's floor, here; and, found by
  plan 2's final review, a 1 MB machine (above) and the arrow keys, which
  went to the console driver as its commands and into the line, Down ending
  it -- a2min's console is a byte stream and never showed it.

- **Too little memory** (plan 2's final review): on a 1 MB IIgs (1,152 KB
  in all; `a2gs start --ram 1M`) the Memory Manager has 863 KB free, the
  largest block 713, when the launcher runs. The VM's load file is 277 KB
  and its nine regions are whole banks; quitting to it, GS/OS's Loader ran
  out and the machine died, "Could not handle error $0201 FF02", or, once,
  the VM loaded and said which bank the Memory Manager refused. Counting
  the code as whole banks too, the VM needs 896 KB, and the launcher now
  says so before it quits: "a2nix: the VM needs 896 KB of memory, and 863
  KB are free", a key, and the Program Launcher. On 2 MB, 1,887 KB are free
  and the REPL comes up; on 3 MB, 2,911.

**Open, for the real machine**: the `$Cxxx` slowdown -- MAME's model of the
slot bus and a2min's 1.024 MHz stretch -- on a line heavy enough in card
accesses to see it; the card's own timing behind the bus, which only the
hardware has; and the speed of a real IIgs's RAM refresh and slow-side
accesses, which MAME models and a2min does not, though here they agreed
within the measurement.

### The card's work, line by line (2026-12-05)

The answers alone could not say the card was used: with no card the VM does
the same work on the CPU and answers the same. So the harness counts it
(`a2gs card`; [the design](superpowers/specs/2026-12-05-card-on-mame-design.md)):
taps on the card's registers count the VM's accesses and each verb it writes
to `CMD`, and a2min counts the same (`verbs:`). `just a2gs-repl` now types
the session twice, once with the card and once with none.

- **With the card, every line's work is a2min's.** Each line's verbs on MAME
  equal a2min's for the same line, and the raw accesses agree too, on all
  seventeen lines -- the `STATUS` polls included, which the design expected
  to differ and only shows. A line with no work still makes 18 accesses: the
  VM finding the card (its `ID`, the `LEN` echo, "Finding the card on MAME"
  below, and `GEOMETRY`, once a line, as `vm_once` starts afresh).

  | Line | Card's work (MAME = a2min) | Accesses |
  |---|---|---:|
  | `1 + 2 * 3` | `GEOMETRY 1, ALU64 1` | 49 |
  | `builtins.map (x: x * 2) [ 1 2 3 ]` | `GEOMETRY 1, ALU64 3` | 111 |
  | `hashString "sha256" "abc"` | `GEOMETRY 1, HASH_INIT 1, HASH_PUSH 1, HASH_FINAL 1` | 59 |
  | a derivation's `outPath` | `GEOMETRY 1`, four each of `HASH_INIT`, `HASH_PUSH`, `HASH_FINAL` | 679 |
  | `genList` of 3,000 | `GEOMETRY 1, RESERVE 7` | 194,068 |
  | a hash of 4 KB (new) | `GEOMETRY 1, HASH_INIT 1, HASH_PUSH 1, HASH_FINAL 1` | 4,407 |
  | 300 lookups in a 300-name set promoted to the card (new) | `GEOMETRY 1, RESERVE 12, LOOKUP 300` | 276,742 |

  The session must have had the card do each of `GEOMETRY`, `HASH_INIT`,
  `HASH_PUSH`, `HASH_FINAL`, `ALU64`, `RESERVE` and `LOOKUP`. It never has
  it collect its own heap (`MARK`, `COMPACT`): that is for when an 8 MB half
  fills, which no line comes near.
- **With no card, none**: zero accesses to slot 4 on every line (watched all
  the same), fifteen answers the host's, and two `E_NOMEM`, each a2min's
  with no card: the 3,000-element `genList` and the lookups, whose
  survivors have nowhere to go without the card's heap. Those two are
  listed in `tests/a2gs/repl.heap`, and only a listed line may be
  `E_NOMEM` with no card, so a CPU path that stopped answering would fail
  the run, not shift its count (the final review).
- **What the card buys, and what it costs** (MAME's emulated seconds; the
  floor is ~1.2 s, "Our REPL answers"):

  | Line | Card | No card |
  |---|---:|---:|
  | a hash of 4 KB | 1.20 | 16.65 |
  | a derivation's `outPath` | 1.75 | 4.08 |
  | `genList` of 3,000 | 11.58 | `E_NOMEM` at 3.32 |
  | 300 lookups in a set on the card's heap | 28.10 | `E_NOMEM` at 13.90 |
  | the short lines, `ALU64` or none | ~1.2 | ~1.2 |

  The hash is the card's clearest win: with no card the line takes 43
  million cycles more (46,476,589 against 3,442,063), ~10,500 a byte of
  `sha256.c` -- three times CARD-ISA.md's ~3,125 for software SHA-256, and
  ~250 bytes a second at 2.8 MHz, a megabyte in about an hour. The
  heap is the other: two lines answer only with it. `LOOKUP` saves 5% of
  its line (a2min: 81,246,466 cycles with the verb masked, 77,319,466
  with it), and `ALU64` a few thousand cycles a multiply. The cost is the
  slot bus: a line that collects copies its survivors to the card. The
  same 300 lookups on a set still young -- not in the session, measured on
  a2min -- take 55,789,282 cycles with the card and 47,693,235 with none,
  17% slower with it; their survivors would have fit the nursery. (These
  a2min figures with the card were measured before the `LEN` echo, which
  adds 1,073 cycles to each.)

### Finding the card on MAME (2026-12-05)

The full session's first run after the line-by-line checks went in failed
on line 11, `f 200`, with the card in slot 4: `error: E_NOCARD`, and the
harness counted no access to slot 4 on that line -- the VM had not used the
card at all. MAME and the card were right; the VM's way of finding the card
was not:

- **Slot 7 answered for it.** With the card, `$C02D` is `$90`: slot 4, and
  slot 7, which is Your Card out of the box and empty. The VM tried slot 7
  first, and took any slot whose `ID` read `$A2` for the card.
- **An empty slot reads the floating bus**: on the IIgs, and in MAME
  (`apple2gs.cpp`, `read_floatingbus`), the byte the video scanner is
  fetching from main memory -- in 80 columns, the text screen's odd
  columns. `$A2` is a `"`. When one was under the scanner at the VM's read,
  slot 7 was the card; `GEOMETRY` then read `STATUS` from the floating bus
  too, found `ERR` set, and the line was `E_NOCARD`. Line 11 came after
  four lines with quotes in them.
- **Reproduced**: a session printing `[ "" "" "" … ]` (quotes in both
  columns of a pair) between `1 + 2 * 3` lines: 7 of 15 lines `E_NOCARD`.
  The first try, printing `"\"\"\"…"`, failed none of 17: every quote sat
  in an even column, aux memory, which the floating bus never shows.
- **The fix** (the owner's choice of probe): the card must also give back
  four bytes written to `LEN` (CARD-ISA.md "Finding the card", `card_echoes`
  in card.c) -- 10 card accesses and 1,073 cycles a line. a2min models the
  case: `A2MIN_FLOAT_SLOT=7` sets slot 7 to Your Card, empty, every read
  `$A2`. `just a2min-gs floating` answered `E_NOCARD` before the fix and the
  host's answer after, and every mutation run now has that slot, which
  catches a VM that takes an `ID` of `$A2` for the card.
  On MAME the quote session then answered all 18 lines with the card, its
  work a2min's on each, and the full session passed.
- **On a real IIgs the same**: the Control Panel's factory setting has slot
  7 Your Card, and with it empty and a quote on the screen the VM would
  have missed its card now and then.
