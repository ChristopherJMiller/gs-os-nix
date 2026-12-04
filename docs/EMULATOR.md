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
  it finds, then sets the bit, so it tests the card. The harness's keys (plan
  task 2) set it in the Control Panel and keep the battery RAM that results
  (`nvram/apple2gs/rtc`, 256 bytes) as a fixture each session starts from,
  so a program on the disk finds the card as it would on a configured
  machine.
- **Screenshots.** MAME's IIgs snapshot is 704 x 231: every line once.
  `a2gs shot` doubles it vertically (nearest neighbour) to 704 x 462, the
  shape of the screen; `--raw` keeps MAME's.
- **MAME's warning** "-video none doesn't make much sense without
  -seconds_to_run" is harmless: `a2gs` ends the run with `stop`.
