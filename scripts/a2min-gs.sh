#!/usr/bin/env bash
# a2min-gs: a2min standing in for the IIgs under GS/OS (plan 2,
# docs/superpowers/plans/2026-12-04-emulated-iigs-2-vm-as-gsos-app.md): the
# harness block, the Memory Manager, the launch, the card's slot, the console.
# Each case passes or fails on its own; named cases run alone.
#
#   a2min-gs.sh A2MIN NBC VM GSAPP [CASE...]
#
# GSAPP is the directory of the test programs (target/gsapp, `just gsapp`).
set -u
A2MIN=$1 NBC=$2 VM=$3 GSAPP=$4
shift 4
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

# fixture NAME [VAR=VALUE...]: the fixture's answer is its .exp's, and a2min exits 0.
fixture() {
    local name=$1 rc
    shift
    "$NBC" "tests/fixtures/$name.nix" -o "$WORK/$name.nbc" || return 1
    env "$@" "$A2MIN" --run-nbc "$VM" "$WORK/$name.nbc" > "$WORK/out" 2>&1
    rc=$?
    if [ $rc -ne 0 ] || ! grep -qxF "result: $(cat "tests/fixtures/$name.exp")" "$WORK/out"; then
        echo "  exit $rc:"
        tail -3 "$WORK/out" | cut -c1-200 | sed 's/^/  /'
        return 1
    fi
}

# Nothing the VM does writes page 3: the harness block is its own (Task 1).
case_page3() { fixture eval-okay-int-compare; }

# app FILE [VAR=VALUE...]: a GS/OS program's run, its console lines (CR, as
# GS/OS writes them) in $WORK/lines; a2min's exit status returned.
app() {
    local file=$1 rc
    shift
    env "$@" "$A2MIN" --run-bin "$GSAPP/$file" > "$WORK/out" 2>&1
    rc=$?
    tr '\r' '\n' < "$WORK/out" > "$WORK/lines"
    return $rc
}
show() { echo "  exit $1:"; tail -4 "$WORK/lines" | cut -c1-200 | sed 's/^/  /'; }

# The Memory Manager as the VM asks it (Task 2): a user ID, a whole bank that
# is not bank 0 or 1, bank 0's largest block, and Quit -- every write to
# memory the program owns.
# launch FILE [VAR=VALUE...]: the program's OMF load file, launched as GS/OS
# launches it (a2min --run-app, Task 6); the output in $WORK/lines.
launch() {
    local file=$1 rc
    shift
    env "$@" "$A2MIN" --run-app "$GSAPP/$file" > "$WORK/out" 2>&1
    rc=$?
    tr '\r' '\n' < "$WORK/out" > "$WORK/lines"
    return $rc
}
mm_lines() {
    grep -qx 'mm: user id ok' "$WORK/lines" &&
    grep -qE '^mm: bank at \$([0-7][0-9A-F]|[0-9A-F][0-9A-F])0000$' "$WORK/lines" &&
    ! grep -qE '^mm: bank at \$0[01]0000$' "$WORK/lines" &&
    grep -qE '^mm: bank 0 largest [1-9][0-9]*$' "$WORK/lines" &&
    grep -qx 'mm: done' "$WORK/lines"
}
case_mm() {
    app mmtest.bin A2MIN_OWN=1
    local rc=$?
    [ $rc -eq 0 ] && mm_lines || { show $rc; return 1; }
}
# A write into a block given back is nobody's: the run stops there.
case_mm-fault() {
    app mmfault.bin A2MIN_OWN=1
    local rc=$?
    [ $rc -eq 3 ] && grep -q 'which no one owns' "$WORK/lines" || { show $rc; return 1; }
}

# The VM's regions from the Memory Manager (Task 3): a fixture that collects,
# promotes to the card and views mature objects, every write to memory the VM
# was given; then with the Memory Manager granting from the top down, so the
# regions land in other banks ($7x); then a machine too small for them.
case_regions() { fixture eval-okay-mature-collection; }
case_regions-top() {
    fixture eval-okay-mature-collection A2MIN_MM_TOP=1 || return 1
    grep -qE '^  regions: \$7[0-9A-F]' "$WORK/out" || { grep regions "$WORK/out"; return 1; }
}
# A machine short of banks (Review Focus 2): with 8, the Loader places the
# VM's code (13 segments, ~262 KB, in banks $02-$06) and three regions fit;
# the VM says what it needs and quits. (With fewer than the code needs, the
# launch itself fails, on a IIgs as GS/OS's Loader error: the VM never runs.)
case_nomem() {
    "$NBC" tests/fixtures/eval-okay-int-compare.nix -o "$WORK/nomem.nbc" || return 1
    A2MIN_RAM_BANKS=8 "$A2MIN" --run-nbc "$VM" "$WORK/nomem.nbc" > "$WORK/out" 2>&1
    local rc=$?
    tr '\r' '\n' < "$WORK/out" > "$WORK/lines"
    [ $rc -eq 1 ] && grep -qE '^a2nix: the VM needs 9 banks of 64 KB, and the Memory Manager refused the [1-9](st|nd|rd|th) \(error \$0201\)$' "$WORK/lines" ||
        { show $rc; return 1; }
}

# The compiler's arena is the nursery's bank, then the stage's, which the
# Memory Manager need not put side by side: a source whose second string
# needs more than the first bank has left (unescape reserves twice a
# string's length) starts the second bank.
case_arena() {
    local a b
    a=$(head -c 22000 /dev/zero | tr '\0' a)
    b=$(head -c 22000 /dev/zero | tr '\0' b)
    printf 'builtins.stringLength "%s" + builtins.stringLength "%s"\n' "$a" "$b" > "$WORK/arena.nix"
    "$A2MIN" --run-nix "$VM" "$WORK/arena.nix" > "$WORK/out" 2>&1
    local rc=$?
    tr '\r' '\n' < "$WORK/out" > "$WORK/lines"
    [ $rc -eq 0 ] && grep -qx 'result: 44000' "$WORK/lines" || { show $rc; return 1; }
}

# The C stack is a bank-0 block the VM asks for (Task 4), as large as it
# can get up to 20 KB: with 12 KB free the deepest nesting (19 KB) is E_NOMEM
# (a2min's exit 1, as for any error; the tripwire's is 3),
# every write inside what the VM owns; with 4 KB, a message and Quit.
case_stack() {
    "$NBC" tests/fixtures/eval-okay-deep-nesting.nix -o "$WORK/deep.nbc" || return 1
    A2MIN_BANK0_FREE=12288 "$A2MIN" --run-nbc "$VM" "$WORK/deep.nbc" > "$WORK/out" 2>&1
    local rc=$?
    tr '\r' '\n' < "$WORK/out" > "$WORK/lines"
    [ $rc -eq 1 ] && grep -qx 'error: E_NOMEM' "$WORK/lines" &&
        grep -qE '^  stack: lowest S \$[0-9A-F]{4}, [0-9]+ bytes under the top$' "$WORK/lines" ||
        { show $rc; return 1; }
}
case_stack-least() {
    "$NBC" tests/fixtures/eval-okay-int-compare.nix -o "$WORK/least.nbc" || return 1
    A2MIN_BANK0_FREE=4096 "$A2MIN" --run-nbc "$VM" "$WORK/least.nbc" > "$WORK/out" 2>&1
    local rc=$?
    tr '\r' '\n' < "$WORK/out" > "$WORK/lines"
    [ $rc -eq 1 ] && grep -qx 'a2nix: the C stack needs 8192 bytes of bank 0, and 4096 are free' "$WORK/lines" ||
        { show $rc; return 1; }
}

# The card is found by its slot's Your Card setting ($C02D), as the IIgs's
# Control Panel sets it, and reached at $E0C0nX (Task 5): SHA-256 on the card
# in slot 4, with a2min ending any access to a slot not set to Your Card. A
# found card is tens of thousands of accesses here; looking for one, a few.
case_slots() {
    fixture eval-okay-hashstring-algos || return 1
    local n
    n=$(sed -n 's/^a2min --run-nbc .* \([0-9]*\) slot accesses$/\1/p' "$WORK/out")
    [ "${n:-0}" -ge 1000 ] || { echo "  the card was not used: ${n:-no} slot accesses"; return 1; }
}

# The launch (Task 6): the same programs' OMF load files, as GS/OS's Loader
# places them -- each segment where the Memory Manager grants it, never bank 0
# or 1, a direct page and stack from bank 0 -- entered with DBR $00, which a
# program must set for itself before it reads a global (the ownership
# tripwire is on). Quit ends the run; returning from the entry is an error.
case_app() {
    launch mmtest.omf A2MIN_OWN=1
    local rc=$?
    [ $rc -eq 0 ] && mm_lines && grep -qx 'mm: data bank $00' "$WORK/lines" || { show $rc; return 1; }
}
case_app-fault() {
    launch mmfault.omf A2MIN_OWN=1
    local rc=$?
    [ $rc -eq 3 ] && grep -q 'which no one owns' "$WORK/lines" || { show $rc; return 1; }
}
case_app-return() {
    launch retapp.omf A2MIN_OWN=1
    local rc=$?
    [ $rc -eq 3 ] && grep -qx 'error: the program returned instead of calling Quit' "$WORK/lines" ||
        { show $rc; return 1; }
}

# The card's work by verb (docs/superpowers/plans/2026-12-05-card-on-mame.md,
# Task 1): every verb written to CMD, counted, which `just a2gs-repl` holds
# MAME's to, line by line. With no card, none.
case_verbs() {
    fixture eval-okay-hashstring-algos || return 1
    grep -qE '^verbs: .*HASH_INIT [0-9]+.*HASH_FINAL [0-9]+' "$WORK/out" ||
        { echo "  with the card: $(grep '^verbs' "$WORK/out" || echo 'no verbs line')"; return 1; }
    fixture eval-okay-hashstring-algos A2MIN_NO_CARD=1 || return 1
    grep -qx 'verbs: none' "$WORK/out" ||
        { echo "  with no card: $(grep '^verbs' "$WORK/out" || echo 'no verbs line')"; return 1; }
}

# An empty slot set to Your Card reads the floating bus, and a '"' under the
# video scanner reads $A2, the card's ID (docs/EMULATOR.md, 2026-12-05):
# A2MIN_FLOAT_SLOT=7 makes slot 7 that slot, every read $A2 -- the IIgs's
# factory setting has slot 7 Your Card. The VM must pass it over for the card
# in slot 4, which must then do the hashing.
case_floating() {
    fixture eval-okay-hashstring-algos A2MIN_FLOAT_SLOT=7 || return 1
    grep -qE '^verbs: .*HASH_INIT [0-9]+' "$WORK/out" ||
        { echo "  the card in slot 4 did not hash: $(grep '^verbs' "$WORK/out" || echo 'no verbs line')"; return 1; }
}

ALL=(page3 mm mm-fault regions regions-top nomem arena stack stack-least slots app app-fault app-return verbs floating)
[ $# -gt 0 ] && ALL=("$@")
fail=0
for c in "${ALL[@]}"; do
    if declare -F "case_$c" > /dev/null && "case_$c"; then echo "ok   $c"; else echo "FAIL $c"; fail=1; fi
done
if [ $fail -eq 0 ]; then echo "A2MIN-GS OK: ${#ALL[@]} cases"; else echo "A2MIN-GS FAILED"; exit 1; fi
