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
