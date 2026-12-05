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

ALL=(page3 mm mm-fault)
[ $# -gt 0 ] && ALL=("$@")
fail=0
for c in "${ALL[@]}"; do
    if declare -F "case_$c" > /dev/null && "case_$c"; then echo "ok   $c"; else echo "FAIL $c"; fail=1; fi
done
if [ $fail -eq 0 ]; then echo "A2MIN-GS OK: ${#ALL[@]} cases"; else echo "A2MIN-GS FAILED"; exit 1; fi
