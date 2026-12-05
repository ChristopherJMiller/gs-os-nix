#!/usr/bin/env bash
# a2min-gs: a2min standing in for the IIgs under GS/OS (plan 2,
# docs/superpowers/plans/2026-12-04-emulated-iigs-2-vm-as-gsos-app.md): the
# harness block, the Memory Manager, the launch, the card's slot, the console.
# Each case passes or fails on its own; named cases run alone.
#
#   a2min-gs.sh A2MIN NBC VM [CASE...]
set -u
A2MIN=$1 NBC=$2 VM=$3
shift 3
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

ALL=(page3)
[ $# -gt 0 ] && ALL=("$@")
fail=0
for c in "${ALL[@]}"; do
    if declare -F "case_$c" > /dev/null && "case_$c"; then echo "ok   $c"; else echo "FAIL $c"; fail=1; fi
done
if [ $fail -eq 0 ]; then echo "A2MIN-GS OK: ${#ALL[@]} cases"; else echo "A2MIN-GS FAILED"; exit 1; fi
