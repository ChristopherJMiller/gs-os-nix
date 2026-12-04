# The emulated IIgs, plan 1: the machine, the harness, a proof program -- Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** An emulated Apple IIgs built entirely by Nix (MAME 0.289 with the a2nix card, Apple's ROM, GS/OS 6.0.4), driven by an agent through a command-line harness (keys, mouse, screen text, screenshots, memory), and proved by a small GS/OS program that GS/OS launches at boot, which uses the console and hashes on the card.

**Architecture:** Nix derivations make the ROM directory (`requireFile`), GS/OS's boot disk and its variants (`cadius` edits of `System.Disk.po`), and the harness package. The harness is a Lua script that MAME runs (`-autoboot_script`), which polls a session directory each frame for commands, and a Python command-line tool that writes those commands and reads the answers. Plan 2 (the VM as a GS/OS application and the REPL in MAME, the spec's steps 4-5) is written after this plan, from what it measures.

**Tech Stack:** Nix (`requireFile`, `fetchurl`, `runCommand`), MAME 0.289 + Lua, Python 3.13 (+ Pillow, pytest), `cadius` 1.4.5, ORCA/C (`orcacc`, `orcalink`), GS/OS 6.0.4.

**Spec:** `docs/superpowers/specs/2026-12-03-emulated-iigs-design.md` (sections 1-3 and 6; sections 4-5 are plan 2's).

**Precondition:** long lists 5/8 (sort) is committed and pushed, and no flake check is running: Task 1 builds MAME from source, the longest job this repository has.

## Global Constraints

- MAME is `.#mame-a2nix` (0.289, pinned by `flake.lock`), never the system's.
- The ROM is `apple2gs.zip`, `sha256-lvd8n89yhUQt+83apP0ReYIBNr3mXo3uy01B2j2qVX8=`, by `requireFile`. **No URL or location for it anywhere in the repository** (D13; owner, 2026-12-03). Its message gives the four CRCs (`8d410067`, `18190283`, `e1c11fb0`, `2d541944`) and the command `nix-store --add-fixed sha256 apple2gs.zip`.
- GS/OS is 6.0.4's `System.Disk.po`: `sha256-SW+NgNUk3tQjmOeyT2JpShVi1Lvl2TPqy/OR86JrWZo=` (MD5 `a2af21d0640abfc5f5919dce4299a104`, as the release's `MD5.txt`), from `https://mirrors.apple2.org.za/ftp.apple.asimov.net/images/gs/os/gsos/Apple_IIGS_System_6.0.4/PO%20Disk%20Images/System.Disk.po`. Fetched, never vendored.
- MAME is started with `LD_LIBRARY_PATH` unset (the owner's login sets it to a host `alsa-lib` that needs `GLIBC_2.43`).
- The default machine: `apple2gs` (ROM 3), `-ramsize 8M`, the card in slot 4, the boot disk in `flop3`. Headless: `-video none -sound none -nothrottle`. Window: `-window -throttle -sound none`. Always `-noreadconfig -skip_gameinfo`, and every MAME directory (`nvram`, `cfg`, `snapshot`, `state`, `diff`) inside the session directory.
- Each session starts from Nix-built defaults: a writable copy of each disk and fresh `nvram`/`cfg`, unless `--keep` names an earlier session to reuse.
- Recipes that need the ROM exit **77** (skipped) when it is not in the store, as `scripts/run-m2.sh` does. Nothing that needs the ROM is in `nix flake check`.
- A harness command that cannot do what it was asked exits non-zero and prints what it saw: the screen's text, the emulated time, the last 20 lines of MAME's log. Never a guess.
- Expected answers come from the host (D7): the SHA-256 of `abc` from `printf abc | sha256sum`.
- Long jobs (MAME's build, `nix flake check`) run alone, in the background.
- Work on `main`; each task ends with `nix flake check -L --max-jobs 2` passing, a commit, and a push.

## Review Focus

1. **MAME dies mid-session** (a crash, a fatal error, `mame` killed): the next command must say "the machine is not running", with the log's tail, within seconds, not wait forever. Pinned by Task 2's `test_dead_machine`.
2. **Text with characters MAME's keyboard posting treats specially** (`{ } [ ] " ; \ ~`, all of which a Nix line has): it must arrive on the IIgs exactly as typed. Pinned by Task 4's echo line.
3. **A wait for text that never comes:** it fails at its emulated timeout and shows the screen. If MAME stalls so that emulated time stops, it fails at a wall-clock cap. Pinned by Task 2's `expect-fail wait-text` line and `test_wall_cap`.
4. **A second `start` with the same name, or a stale session left by a killed run:** the first is refused while it runs ("session N is running, pid P"); the stale one is cleaned up and started over. Pinned by Task 2's `test_session_names`.
5. **No card, or the card in another slot:** the proof program says "no card in slot N" and quits cleanly, never hangs on the card's registers. Pinned by Task 4's `--no-card` run.

---

### Task 1: The machine, built by Nix, booting to the Finder with the card readable

**Files:**
- Create: `nix/pkgs/apple2gs-roms.nix`, `nix/pkgs/gsos-604.nix`, `nix/lib/mkA2gsDisk.nix`, `docs/EMULATOR.md`
- Create: `tools/a2gs/a2gs/__init__.py`, `tools/a2gs/a2gs/__main__.py`, `tools/a2gs/a2gs/cli.py`, `tools/a2gs/a2gs/session.py`, `tools/a2gs/a2gs/proto.py`, `tools/a2gs/harness.lua`, `nix/pkgs/a2gs.nix`
- Create: `tools/a2gs/tests/test_proto.py`, `tools/a2gs/tests/test_session.py`
- Modify: `flake.nix` (`ours`, `packages`, `apps`, `checks`), `justfile` (`a2gs`, `a2gs-unit`, `a2gs-boot`), `docs/SOURCES.md`, `docs/DECISIONS.md` (D13 amended), `docs/RUNNING.md` (Route 3, setup), `README.md` (quick start)
- Possibly modify: `mame/a2nix.cpp` (only if MAME 0.289 does not compile it)

**Interfaces:**
- Produces (Nix, in `ours`):
  - `apple2gs-roms`: a directory holding `apple2gs.zip` (a symlink to the `requireFile` path), for `-rompath`.
  - `gsos-604`: `$out/System.Disk.po`.
  - `mkA2gsDisk { name, start ? null, data ? { }, cardSlot ? 4 }`: `$out/boot.po` and `$out/boot.json` (`{"card_slot": 4}`). It copies `System.Disk.po`. With `start` (a GS/OS load file), it replaces `/System.Disk/System/Start` with it as type `$B3`, aux `$DB03` (`cadius ADDFILE` of a file named `Start#B3DB03`). It creates `/System.Disk/Data/` holding `CARD.SLOT` (the slot as one ASCII digit, type TXT `#040000`) and each `data` entry (`name = path`).
  - `a2gs-disk-finder = mkA2gsDisk { name = "finder"; }` (Start stays the Finder).
  - `a2gs`: the harness. `bin/a2gs` runs `python3 -m a2gs` with `PYTHONPATH` at `tools/a2gs` (Python 3.13 with Pillow), and with `A2GS_MAME`, `A2GS_ROMPATH`, `A2GS_LUA` and `A2GS_DISK` (default `a2gs-disk-finder`) in its environment.
- Produces (Python, `tools/a2gs/a2gs/`):
  - The session directory: `$A2GS_ROOT/<name>/` (`A2GS_ROOT` defaults to `${XDG_RUNTIME_DIR:-/tmp}/a2gs`). It holds `pid`, `mame.log`, `machine.json` (the flags it was started with, `card_slot`, the disk paths), `disk/`, `nvram/`, `cfg/`, `snap/`, `sta/`, `diff/` and `ctl/`.
  - `proto.py`: `encode_cmd(verb: str, args: list[bytes]) -> bytes` (line 1 the verb, then one line per argument, hex) and `decode_rsp(raw: bytes) -> Rsp`. `Rsp(ok: bool, time: float, message: str, payload: bytes)`; the wire form is `ok <time>\n<payload>` or `err <time> <message>\n`. `Session.call(verb, *args, timeout_wall=30.0) -> Rsp` writes `ctl/cmd.NNNNNN.tmp`, renames it to `ctl/cmd.NNNNNN` (6 digits, from 1, the counter in `ctl/seq` under `fcntl.flock`), and waits for `ctl/rsp.NNNNNN`. It raises `MachineDead(log_tail)` if the pid is gone, and `WallTimeout` past `timeout_wall`.
  - `session.py`: `start(name: str, ram: str, card_slot: int | None, disks: list[Path], window: bool, keep: bool) -> Session`, `stop(name)`, `status(name) -> dict`, `latest() -> str`.
  - CLI (`python3 -m a2gs`): `start [--name N] [--ram 8M] [--card-slot S | --no-card] [--disk PATH]... [--window] [--keep]`, `stop`, `status`, `peek ADDR [LEN]`, `poke ADDR HEX`, `shot FILE [--raw]`, `log [-n N]`, each with `--name` (default: the latest session). The first `--disk` goes in `flop3`, a second in `flop4`. `--card-slot` defaults to the boot disk's `boot.json`, and a different one is refused, since the disk's `CARD.SLOT` would disagree. `shot` copies MAME's snapshot (704 × 231 in the spike) scaled 2× vertically with Pillow (nearest neighbour); `--raw` keeps MAME's.
- Produces (Lua, `tools/a2gs/harness.lua`): reads `A2GS_CTL` (the `ctl/` path) from the environment. It polls for `cmd.<next>` every frame, answers into `rsp.<next>.tmp`, then renames it with `os.rename`. Verbs: `time`, `peek <addr> <len>` (payload: the bytes, hex), `poke <addr> <hexbytes>`, `snap` (payload: the new file's name), `quit`. An unknown verb is `err`.

- [ ] **Step 1: Write the unit tests** (ROM-free; `tools/a2gs/tests/`):
  - `test_proto.py`:
    - `test_cmd_round_trip`: `encode_cmd("peek", [b"E0C0C1", b"1"])` decodes back to the same verb and arguments, and arguments holding `\n`, `{` and `\xff` survive.
    - `test_rsp_ok` and `test_rsp_err`: `decode_rsp(b"ok 12.5\nA2")` gives `ok=True, time=12.5, payload=b"A2"`; `decode_rsp(b"err 3.0 unknown verb frob\n")` gives `ok=False, message="unknown verb frob"`.
    - `test_seq_monotonic`: two `Session` objects over one directory, called in turn, get sequence numbers 1, 2, 3, 4.
  - `test_session.py`:
    - `test_mame_argv`: for `ram="8M", card_slot=4, window=False`, the argv contains, in order, `apple2gs -ramsize 8M -sl4 a2nix -flop3 <disk>`, plus `-video none -sound none -nothrottle -noreadconfig -skip_gameinfo -autoboot_script` and every `-*_directory` inside the session. `--no-card` gives no `-sl4`.
    - `test_env_clears_ld_library_path`: `mame_env({"LD_LIBRARY_PATH": "/x", "HOME": "/h"})` has no `LD_LIBRARY_PATH` and keeps `HOME`.
    - `test_disk_copied_writable`: `start` (with MAME stubbed by `A2GS_MAME=/bin/true`) copies a read-only disk into `disk/`, mode `0644`.

- [ ] **Step 2: Watch them fail.** Run `nix develop -c python3 -m pytest tools/a2gs/tests -q`. Expected: import errors (no `a2gs` package yet).

- [ ] **Step 3: Implement** `proto.py`, `session.py`, `cli.py` and `harness.lua` with the verbs above, `apple2gs-roms`, `gsos-604`, `mkA2gsDisk`, `a2gs-disk-finder` and `a2gs`. Also:
  - In `flake.nix`: `packages.a2gs`, `apps.a2gs`, and `checks.a2gs-unit` (pytest over `tools/a2gs/tests`, no ROM).
  - In the `justfile`:
    - `a2gs *args` runs `nix run .#a2gs -- {{args}}`;
    - `a2gs-unit` runs the pytest;
    - `a2gs-boot` exits 77 unless `nix build .#apple2gs-roms --no-link` succeeds.

- [ ] **Step 4: Unit tests pass.** `nix develop -c python3 -m pytest tools/a2gs/tests -q`: all pass.

- [ ] **Step 5: Build MAME with the card, alone, in the background.** `nix build .#mame-a2nix -L > target/build/mame-build.log 2>&1`. It takes hours. If it fails to compile `a2nix.cpp`, fix it against 0.289's a2bus API (RUNNING.md "ROMs" names the known drifts: `reset_from_bus()`, a const `take_c800()`), and say what changed in the commit. Then run `nix build .#mame-a2nix && ./result/bin/mame -listslots apple2gs | grep a2nix`: one line per slot.

- [ ] **Step 6: Boot it.** `just a2gs-boot`. It runs `a2gs start`, waits 100 emulated seconds (polling `time`), runs `a2gs peek 0xE0C0C1` and `a2gs shot target/build/a2gs-finder.png`, then `a2gs stop`. Expected:
  - the peek is `A2`, the card's ID (`card.c`: `CARD_ID` at `REG_CTRL`);
  - the screenshot shows the Finder, with `System.Disk` on the desktop;
  - with the ROM removed from the store (`nix store delete` of the `requireFile` path), it exits 77 with the add command in its message. Add the ROM back afterwards from `~/.local/share/gs-os-nix/roms/apple2gs.zip` with that same command.

  If the peek is not `A2` (the Control Panel's slot 4 setting may hide the card), stop and record it in `docs/EMULATOR.md`. Task 2's keys then set slot 4 to "Your Card" in the Control Panel, and the resulting `nvram/apple2gs/rtc` becomes the fixture `tools/a2gs/bram/slot4-card.rtc`, copied into each new session. Its origin is written beside it.

- [ ] **Step 7: Documents.**
  - `docs/RUNNING.md`: a new "Route 3 -- GS/OS in MAME" (setup and booting; Task 2 adds the harness). It says:
    - what is needed: the ROM file, ~hours and several GB of memory for MAME's first build, the disk space;
    - the one manual step, `nix-store --add-fixed sha256 apple2gs.zip`, and to keep the file, since a garbage collection drops it;
    - `nix run .#a2gs -- start --window` and `just a2gs-boot`;
    - the `LD_LIBRARY_PATH` trap.

    Add the route to the routes table.
  - `README.md`: one quick-start line pointing to Route 3.
  - `docs/SOURCES.md`: GS/OS 6.0.4 (URL, SHA-256, MD5) and the ROM (SHA-256, the four CRCs, no location).
  - `docs/DECISIONS.md` D13: a dated paragraph saying the ROM now comes in by `requireFile`, pinned and added by hand.
  - `docs/EMULATOR.md`: begun, with "Findings" and an entry for each:
    - the MAME build: time, and any fixes to `a2nix.cpp`;
    - boot time to the Finder, emulated and wall;
    - the card's ID read under GS/OS, and whether the Control Panel had to change.

- [ ] **Step 8: Gates, commit, push.** `git add -A`, `nix flake check -L --max-jobs 2` (background, alone): `all checks passed!`. Commit "emulated IIgs 1/5: the machine built by Nix -- MAME with the card, the ROM by requireFile, GS/OS 6.0.4's disk, a2gs start/peek/shot", with the build time and boot time measured. Push.

### Task 2: The harness: keys, the text screen, waiting, scripts, save states

**Files:**
- Create: `tools/a2gs/a2gs/screen.py`, `tools/a2gs/a2gs/keys.py`, `tools/a2gs/a2gs/script.py`, `tools/a2gs/selftest.a2gs`
- Create: `tools/a2gs/tests/test_screen.py`, `tools/a2gs/tests/test_keys.py`, `tools/a2gs/tests/test_script.py`, `tools/a2gs/tests/test_live.py`
- Modify: `tools/a2gs/harness.lua`, `tools/a2gs/a2gs/cli.py`, `tools/a2gs/a2gs/session.py`, `justfile` (`a2gs-selftest`), `docs/RUNNING.md`, `docs/EMULATOR.md`

**Interfaces:**
- Consumes: `Session.call`, `proto`, the session directory (Task 1).
- Produces:
  - Lua verbs:
    - `post <hextext>` (`natkeyboard:post`);
    - `press <frames> <port:field>...` (hold the named input fields for that many frames, then release);
    - `ports` (payload: every `port:field` name, one a line);
    - `screen` (payload: 1,024 bytes of `$E00400-$E007FF`, 1,024 of `$E10400-$E107FF`, then the bytes of `$C01A` TEXT, `$C01F` 80COL, `$C01E` ALTCHAR, `$C01C` PAGE2 and `$C029` NEWVIDEO);
    - `save <name>` and `load <name>`.

    `save` answers `err card used since boot` once a read or write tap on the card's `$C0n0-$C0nF` (banks `$00` and `$E0`) has fired.
  - `screen.py`:
    - `decode_text(main: bytes, aux: bytes, col80: bool, altchar: bool) -> list[str]`: 24 rows of 40 or 80 characters. Row `r` starts at `0x80 * (r % 8) + 0x28 * (r // 8)`. In 80 columns, even columns come from `aux` and odd ones from `main`.
    - `char_of(b: int, altchar: bool) -> str`:
      - `$A0-$FF` → `chr(b - 0x80)`;
      - `$80-$9F` → `chr(b - 0x40)`;
      - `$00-$1F` → `chr(b + 0x40)`;
      - `$20-$3F` → `chr(b)`;
      - `$40-$5F` → `░` with `altchar` (MouseText), else `chr(b)`;
      - `$60-$7F` → `chr(b)`.
    - `mode_of(switches: bytes) -> str`: `"text40"`, `"text80"`, `"shr"` (NEWVIDEO bit 7) or `"graphics"`.
  - `keys.py`: `parse_chord(spec: str) -> list[str]` maps names to `port:field` names, with `+` joining a chord. The names: `Return Esc Tab Delete Space Left Right Up Down Ctrl OpenApple Option Shift Reset`, letters and digits. Its table is filled from Lua's `ports` listing, with the listing's MAME version in a comment. An unknown name raises `UnknownKey`, listing the known ones.
  - `script.py`: `run_script(session, path: Path, out_dir: Path) -> int`. Each line is shell-split, and `#` starts a comment. A line is any CLI command, or:
    - `expect-peek ADDR HEX`;
    - `expect-fail COMMAND...` (fails unless the command fails);
    - `sleep SECONDS` (emulated).

    `$OUT` expands to `out_dir`. It stops at the first failing line, printing the line number, and writes `transcript.txt` (each command and its result) to `out_dir`.
  - CLI:
    - `type TEXT`, where `\r` and `\n` are Return, `\t` is Tab, `\e` is Esc and `\\` is a backslash;
    - `key CHORD...`;
    - `text [--raw]`: the decoded screen; in SHR it exits 1 with "not a text mode: shr";
    - `wait-text REGEX [--timeout S] [--wall-cap S]`: polls `screen` until the regex matches the decoded rows joined with `\n`. The timeout is emulated (default 60), the wall cap defaults to `30 + 2 × timeout`. A failure prints the screen;
    - `run SCRIPT [--out DIR]`;
    - `save NAME`, `load NAME`;
    - `ports`.

- [ ] **Step 1: Unit tests** (ROM-free):
  - `test_screen.py`:
    - `test_banner_40col`: a main page with the bytes for `Apple IIgs` (`$C1 $F0 $F0 $EC $E5 $A0 $C9 $C9 $E7 $F3`) at row 0, column 15, the rest `$A0`, decodes row 0 to 15 spaces + `Apple IIgs` + 15 spaces.
    - `test_80col_interleave`: `aux[0]=$C1` and `main[0]=$C2` give row 0 starting `AB`.
    - `test_row_addresses`: rows 0, 1, 8 and 23 start at offsets `0x000`, `0x080`, `0x028` and `0x3D0`.
    - `test_char_map`: `$01` → `A` (inverse), `$41` with `altchar` → `░`, `$41` without → `A`, `$E1` → `a`.
    - `test_mode_of`: NEWVIDEO `$80` → `shr`; TEXT and 80COL both set → `text80`.
  - `test_keys.py`:
    - `test_chord`: `parse_chord("Ctrl+OpenApple+Esc")` gives three field names;
    - `test_unknown`: `parse_chord("Hyper")` raises `UnknownKey`.
  - `test_script.py`:
    - `test_comments_and_out`: a `#` line runs nothing, and `$OUT` expands.
    - `test_stops_at_first_failure`: the second of three lines failing returns 1 with "line 2", and the third never runs (against a fake session).
    - `test_expect_fail`: `expect-fail` passes when the command fails, and fails when it passes.
  - `test_live.py`: skipped unless `A2GS_LIVE=1` (the ROM's recipes set it):
    - `test_dead_machine`: `start`, kill MAME's pid, then `text` raises `MachineDead` within 5 s, with the log's tail;
    - `test_wall_cap`: `wait-text NEVER --timeout 1000 --wall-cap 5` fails within 10 s;
    - `test_session_names`: a second `start --name x` while `x` runs is refused, naming the pid. After `kill -9` of both MAME and the CLI's lock holder, `start --name x` cleans up the stale `x` and starts.

- [ ] **Step 2: Watch them fail**, as in Task 1 Step 2.

- [ ] **Step 3: Implement** `screen.py`, `keys.py` (after listing `ports` on the live machine), `script.py`, the Lua verbs and the CLI commands.

- [ ] **Step 4: The self-test script** `tools/a2gs/selftest.a2gs`, run by `just a2gs-selftest` (exit 77 without the ROM; it sets `A2GS_LIVE=1` and also runs `test_live.py`):
  ```
  wait-text "ROM Version" --timeout 20
  shot $OUT/banner.png
  expect-peek 0xE0C0C1 A2
  sleep 100
  shot $OUT/finder.png
  expect-fail text
  key Ctrl+OpenApple+Esc
  wait-text "Control Panel" --timeout 10
  key Esc
  expect-fail wait-text "NO SUCH TEXT" --timeout 2
  save finder
  ```
  Expected: `transcript.txt` with every line `ok`, the two PNGs showing the boot banner and the Finder. `save finder` either succeeds (the Finder never touched the card) or answers `card used since boot`. Record which in EMULATOR.md.

- [ ] **Step 5: Documents.** RUNNING.md Route 3 gets the harness: each command with an example, sessions and where files go, scripts, and what `save` refuses. EMULATOR.md: the key names MAME 0.289 gives, and the CDA menu as a text-mode check.

- [ ] **Step 6: Gates, commit, push**, as Task 1 Step 8. Commit "emulated IIgs 2/5: the harness -- keys, the text screen, wait-text, scripts, save states; self-test".

### Task 3: The mouse

**Files:**
- Modify: `tools/a2gs/harness.lua`, `tools/a2gs/a2gs/cli.py`, `tools/a2gs/selftest.a2gs`, `docs/RUNNING.md`, `docs/EMULATOR.md`
- Create: `tools/a2gs/a2gs/mouse.py`, `tools/a2gs/tests/test_mouse.py`

**Interfaces:**
- Consumes: `Session.call`, `ports`, `script.py` (Tasks 1-2).
- Produces:
  - Lua `mouse <dx> <dy> <buttons> <frames>`: over `frames` frames, it moves the ADB mouse by at most `MOUSE_STEP` counts a frame on each axis and holds the buttons (bit 0 the button).
  - `mouse.py`: `plan_moves(x: int, y: int, scale: tuple[float, float]) -> list[tuple[int, int]]` gives the deltas from (0, 0) to screen pixel (x, y) of the 640 × 200 super hi-res screen. Absolute positioning is "home then step": a move of `-4000, -4000` pins the cursor at the top left, then steps of at most `MOUSE_STEP` counts follow, small enough that the tracking's acceleration never engages.
  - CLI:
    - `mouse move X Y`;
    - `mouse click [X Y]` (press for 3 frames, release);
    - `mouse drag X1 Y1 X2 Y2`;
    - `mouse calibrate`: measures counts per pixel by moving a known count and finding the cursor in two screenshots, then writes `scale` to `machine.json`.

- [ ] **Step 1: Find the technique.**
  - List the mouse's input fields with `ports` (expect an X axis, a Y axis and a button under the ADB mouse's port).
  - Try driving them from Lua: set the axes' values each frame, or override their reading.
  - If MAME 0.289's Lua cannot move the IIgs mouse at all, **stop**: record what was tried in EMULATOR.md and bring it to the owner, rather than build on a guess.
  - Fix `MOUSE_STEP` at the largest step that moves the cursor linearly, measured: moving 100 counts as 10 × 10 lands exactly where 100 × 1 does.
  - Measure where the 640 × 200 super hi-res screen sits in a raw snapshot (its left and top border, and the horizontal scale), and keep them as `SHR_ORIGIN` and `SHR_SCALE` in `mouse.py`. Every screen coordinate the harness takes is in that 640 × 200 space.

- [ ] **Step 2: Unit tests.** `test_mouse.py`:
  - `test_home_first`: `plan_moves` starts with the home move;
  - `test_steps_bounded`: no step exceeds `MOUSE_STEP`;
  - `test_sum`: the steps after home sum to `(round(x * sx), round(y * sy))`.

- [ ] **Step 3: Implement**, watching the tests fail first, then pass.

- [ ] **Step 4: The live test**, appended to `selftest.a2gs` after the Finder is up:
  ```
  mouse calibrate
  shot $OUT/before-menu.png
  mouse click 360 5
  shot $OUT/special-menu.png
  expect-shot-differs $OUT/before-menu.png $OUT/special-menu.png 330 12 120 60 0.10
  ```
  `expect-shot-differs A B X Y W H FRACTION` is a new script command (in `script.py`, with a unit test). It fails unless at least `FRACTION` of the pixels in that rectangle of the 640 × 200 screen differ between the two shots. Here it asks that the Special menu dropped down under its title. Fix the title's x from the Finder screenshot if 360 is off, and record the coordinate in the script's comment.

- [ ] **Step 5: Documents, gates, commit, push.** RUNNING.md: the mouse commands, calibration, and what an agent should expect. EMULATOR.md: the technique, `MOUSE_STEP`, the scale. Commit "emulated IIgs 3/5: the mouse -- move, click, drag; the Special menu opened by a click".

### Task 4: A proof program GS/OS launches at boot

**Files:**
- Create: `target/a2gs/proof.c`, `tests/a2gs/proof.a2gs`, `tests/a2gs/proof-nocard.a2gs`
- Modify: `flake.nix` (`a2gs-proof` program, `a2gs-disk-proof`), `justfile` (`a2gs-proof`), `docs/RUNNING.md`, `docs/EMULATOR.md`

**Interfaces:**
- Consumes: `mkA2gsDisk` (Task 1), `run_script`, `type`, `wait-text` (Task 2).
- Produces:
  - `a2gs-proof`: `$out/proof` (an OMF load file from `orcacc` + `orcalink`, not `omf2bin`).
  - `a2gs-disk-proof = mkA2gsDisk { name = "proof"; start = a2gs-proof + "/proof"; }`.
  - `proof.c`, an ORCA/C program, uses GS/OS calls only (`<gsos.h>`'s class-1 calls: `OpenGS`, `ReadGS`, `WriteGS`, `CloseGS`, `QuitGS`), with no stdio. In order, it:
    1. opens `.CONSOLE` and writes `a2nix proof` and a Return;
    2. reads `/System.Disk/Data/CARD.SLOT` (one digit);
    3. reads the card's ID at `$E0C0n1` by absolute long addressing (`n` = 8 + slot), and writes `card in slot S` or `no card in slot S`. With no card it goes straight to step 6;
    4. hashes `abc` on the card with `HASH_PUSH` and `HASH_FINAL`, as CARD-ISA.md's sequence and `card.c`'s `card_hash` do (every register by long addressing), and writes the 64 hex digits of `P0`;
    5. writes `echo> `, reads characters from `.CONSOLE` up to a Return, and writes `got: ` and the line;
    6. writes `bye` and calls `QuitGS`.

- [ ] **Step 1: The expected answer, from the host.** `printf abc | sha256sum`: `ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad`.

- [ ] **Step 2: The run scripts.** `tests/a2gs/proof.a2gs`:
  ```
  wait-text "a2nix proof" --timeout 150
  wait-text "card in slot 4"
  wait-text "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"
  wait-text "echo> "
  type '{ a = [ 1 "x;y" ]; b = ./c~d\\e; }\r'
  wait-text 'got: \{ a = \[ 1 "x;y" \]; b = \./c~d\\e; \}'
  wait-text "bye"
  shot $OUT/proof.png
  ```
  `tests/a2gs/proof-nocard.a2gs` runs with `start --no-card --disk <proof disk>` and expects `no card in slot 4`, then `bye`, within 150 emulated seconds.

- [ ] **Step 3: Watch them fail.** `just a2gs-proof` (exit 77 without the ROM). It starts a session on `a2gs-disk-proof`, runs both scripts, and stops. Expected before `proof.c` exists: the build fails. With a stub `proof.c` that only opens `.CONSOLE` and writes `a2nix proof`: the first script fails at line 2.

- [ ] **Step 4: Implement `proof.c`**, the derivations and the recipe.

- [ ] **Step 5: Watch them pass.** `just a2gs-proof`: both transcripts all `ok`. If `.CONSOLE` will not open, or `QuitGS` crashes, record what happened, with screenshots, in EMULATOR.md. Then change the program until it passes, saying in the commit what had to change.

- [ ] **Step 6: Documents, gates, commit, push.**
  - EMULATOR.md:
    - `.CONSOLE` without a shell (80 columns or 40; how a line is read);
    - the card under GS/OS: long addressing, and interrupts on during the hash;
    - what `QuitGS` from `Start` does;
    - boot time to the program, emulated and wall;
    - `System.Disk.po`'s free blocks after the swap, and what that means for the VM's ~255 KB load file (plan 2).
  - RUNNING.md: `just a2gs-proof`.

  Commit "emulated IIgs 4/5: a proof program GS/OS launches at boot -- .CONSOLE, the card's hash, an echoed line".

### Task 5: Status, and plan 2's inputs

**Files:**
- Modify: `docs/STATUS.md`, `docs/EMULATOR.md`

- [ ] **Step 1: Measure what plan 2 needs**, with the harness on the proof disk, and record each in EMULATOR.md "For plan 2":
  - the largest bank-0 block GS/OS 6.0.4 grants once booted (a `MaxBlock`-style probe in `proof.c`, or `peek` of the Memory Manager's state if the probe is not worth it: say which);
  - whether the Loader honours a bank-aligned zero-filled segment (a second tiny load file with one such 64 KB segment, launched the same way, that prints its address);
  - the free space on the boot disk, and whether the VM's load file fits after trimming (`BASIC.System`, `Icons`, `CDevs`), or needs a second disk in `flop4`.

- [ ] **Step 2: STATUS.md**: the "after M3" roadmap gets this round as item 0, with long lists 6-8 parked behind it, and the date. Plan 1's tasks are struck as done, and plan 2 is named as next.

- [ ] **Step 3: Gates, commit, push.** Commit "emulated IIgs 5/5: status, and what plan 2 needs -- bank 0, the Loader's alignment, the boot disk's room, measured".
