#!/usr/bin/env bash
# Prove the VM's collector tests can FAIL (DECISIONS.md D14, D20).
#
# Every way of getting the remembered set wrong is silent: a field that is not
# recorded, not evacuated or not written back leaves a card object holding a
# stale nursery address, which reads back as some other object -- a plausible
# wrong answer. The same is true of an object too small to hold its forwarding
# pointer. So this breaks the VM in specific ways, one at a time, rebuilds it
# with ORCA/C, and requires the fixtures below to notice in at least one mode:
#
#   limit:0   a normal run
#   limit:1   the remembered set shrunk to one entry, so it fills
#   period:K  GC stress at every K-th boundary, which puts collections between
#             a `let`'s ENV_NEW and its ENV_SETs, and at every phase of a
#             program. Not stress at EVERY boundary: that promotes each value
#             before it can be stored, so the set is never used.
#   reserve:1 every nursery_reserve() collects (A2MIN_RESERVE_STRESS): each is a
#             mid-instruction collection, so a site that keeps a view or a
#             local across one reads a forwarded object
#   mask:M    a normal run with verbs M on the CPU (A2MIN_VERB_MASK): 4 puts
#             SHA-256 on sha256.c, a path no other mode reaches
#   both:K    period:K with a one-entry set. The only mode in which ENV_SET
#             finds the set full: without it, "store_field ignores a full set"
#             survived, because only the period modes reach store_field with a
#             young value and only limit:1 fills the set. K = 4 because it
#             takes two young stores between collections: measured on the
#             mutated VM, K = 2 and 3 miss it and every K from 4 to 9 catches it.
#   mature:K  both:4, and every K-th promotion followed by a collection of mature
#             space (A2MIN_MATURE_STRESS): the card's moving collector, with a
#             full set's collections too. Only MATURE_FIXTURES, which between
#             them catch every mature mutation in it (measured: each mutation
#             against every fixture), because the mode costs ~6x GC stress.
#
# The signature check (ed25519.c) runs in no fixture: its mutations
# (mutate_sig) are held instead to SIG_LINES of tests/sig/*.vec through
# `a2min --sig` with no card (docs/ED25519.md) -- a line for each of
# libsodium's rules, and the plan's Review Focus 1-4: SHA-512's padding
# boundary as R || A || M meets it, S at L, R = p + 2, ok and fail
# interleaved, and a valid line from each of host.vec's two keys, whose A's
# sign bits differ. 20 lines, 11 of them reaching the curve: ~45 s a run.
#
# PLAIN_FIXTURES run in no mode that collects at a period: they exist to show
# a plain run, and under period stress they pass the budget below (measured:
# eval-okay-mature-collection, 139M cycles plain and over 500M at period 2).
# MUTATION_ONLY=<substring> runs just the mutations whose name contains it.
#
# The mutations are applied to a COPY of the sources in a temporary directory,
# never to the tree. The first version edited the tree in place and restored it
# from a trap; a SIGKILL (the low-memory reaper) skips every trap, and twice
# left a mutation behind in target/vm/c.
#
# Usage: mutation-vm.sh <a2min> <nbc>
# Needs orcabuild on PATH (the devShell, or the flake check's inputs).
set -uo pipefail

A2MIN="$1"
NBC="$2"
# The derivation fixtures first: they are cheap, and run_suite stops at the
# first wrong answer, so a mutation they catch costs seconds. The refusal is a
# fixture too -- its .exp is the error line (scripts/scoreboard.py).
FIXTURES="eval-okay-print-rules eval-okay-tryeval-mature eval-okay-mature-collection eval-okay-long-list-readers eval-okay-long-list-copies eval-okay-long-list-ring eval-okay-long-list-result eval-okay-long-genlist-map-small eval-okay-long-filter-partition-small eval-okay-long-concatmap-small eval-okay-long-catattrs-small eval-okay-long-sort-small eval-okay-long-sort-records-small eval-okay-long-sort-young eval-okay-deep-nesting eval-okay-listtoattrs-long-names eval-okay-big-constants eval-okay-tostring-powers eval-okay-int-compare eval-okay-gsos-read eval-okay-gsos-exists eval-okay-gsos-types eval-okay-gsos-hash eval-okay-gsos-getenv eval-fail-gsos-readfile-missing eval-fail-gsos-readfile-dir eval-fail-gsos-readfile-nul eval-fail-gsos-readfile-dangling eval-fail-gsos-symlink-loop eval-fail-gsos-readdir-file eval-fail-gsos-relative eval-fail-gsos-hashfile-order eval-fail-gsos-getenv-int eval-fail-gsos-type-through-link refuse-realise-readfile refuse-colon-readfile refuse-root-pathexists eval-okay-hashstring-algos eval-okay-hashstring-context eval-fail-hashstring-md5-int eval-okay-attrpos eval-okay-attrpos-insert eval-okay-attrpos-derivation eval-fail-attrpos-name eval-fail-attrpos-set eval-fail-attrpos-order eval-okay-path-interp eval-fail-path-interp-int eval-fail-path-interp-context eval-fail-path-interp-order eval-okay-fromtoml-rules eval-fail-fromtoml-inline-header eval-fail-fromtoml-aot-inline eval-fail-fromtoml-context eval-fail-fromtoml-date eval-fail-fromtoml-dotted-reopen eval-fail-fromtoml-duplicate eval-fail-fromtoml-escape eval-fail-fromtoml-float-overflow eval-fail-fromtoml-header-dotted eval-fail-fromtoml-header-twice eval-fail-fromtoml-inline-comma eval-fail-fromtoml-inline-extend eval-fail-fromtoml-inline-newline eval-fail-fromtoml-int-overflow eval-fail-fromtoml-leading-zero eval-fail-fromtoml-nul eval-fail-fromtoml-same-line eval-fail-fromtoml-time eval-fail-fromtoml-type eval-fail-fromtoml-uncaught eval-okay-findfile eval-fail-findfile-order eval-fail-findfile-prefix-context eval-fail-findfile-uncaught eval-fail-findfile-noattr refuse-gsos-findfile refuse-findfile-corepkgs eval-okay-import-values eval-fail-scopedimport-scope refuse-gsos-import eval-okay-gsos-builtins refuse-gsos-readfile refuse-gsos-hashfile refuse-gsos-fetchtarball eval-okay-regex-rules eval-fail-regex-first eval-fail-regex-escape eval-fail-regex-signed eval-fail-regex-dash eval-fail-regex-invalid eval-fail-regex-class eval-fail-regex-context eval-fail-regex-path eval-fail-regex-space eval-okay-builtins-corners eval-fail-topath-relative eval-fail-builtins-missing eval-okay-toxml-rules eval-fail-toxml-throw eval-fail-toxml-type-first eval-fail-toxml-drvpath-first eval-okay-fromjson-rules eval-fail-fromjson-after eval-fail-fromjson-context eval-fail-fromjson-control eval-fail-fromjson-empty eval-fail-fromjson-escape eval-fail-fromjson-exponent eval-fail-fromjson-fraction eval-fail-fromjson-high-surrogate eval-fail-fromjson-leading-zero eval-fail-fromjson-literal eval-fail-fromjson-low-surrogate eval-fail-fromjson-nul eval-fail-fromjson-nul-key eval-fail-fromjson-overflow eval-fail-fromjson-partial-bom eval-fail-fromjson-trailing-comma eval-fail-fromjson-unsigned eval-fail-fromjson-unterminated eval-fail-fromjson-utf8 eval-okay-tojson refuse-tojson-path eval-fail-tojson-continuation eval-fail-tojson-function eval-fail-tojson-incomplete eval-fail-tojson-order eval-fail-tojson-tostring-int eval-okay-function-args eval-fail-functionargs-int eval-fail-functionargs-functor eval-okay-versions-names eval-fail-compareversions-context eval-fail-compareversions-order eval-fail-splitversion-int eval-fail-parsedrvname-context eval-fail-replacestrings-from eval-fail-replacestrings-lengths eval-fail-replacestrings-to eval-fail-replacestrings-s-first eval-fail-replacestrings-from-first eval-fail-replacestrings-first-use eval-okay-sort eval-okay-sort-noorder eval-fail-sort-bool eval-fail-sort-elements-first eval-fail-sort-function eval-fail-sort-function-first eval-fail-sort-list eval-okay-attr-primops eval-fail-catattrs-element eval-fail-catattrs-name-context eval-fail-groupby-name eval-fail-groupby-context eval-fail-groupby-function eval-fail-zipattrswith-function eval-fail-mapattrs-set eval-fail-closure-mixed-keys eval-fail-closure-no-key eval-fail-closure-no-operator eval-fail-closure-operator-list eval-fail-closure-set-keys eval-okay-dynamic-attrs eval-fail-dynattr-context eval-fail-dynattr-has-null eval-fail-dynattr-int eval-fail-dynattr-nested eval-fail-dynattr-path eval-fail-dynattr-prefix eval-fail-dynattr-select-context eval-fail-dynattr-select-int eval-fail-dynattr-select-null eval-fail-dynattr-select-or-null eval-fail-dynattr-static eval-fail-dynattr-tostring eval-fail-dynattr-tryeval eval-fail-dynattr-twice eval-okay-floats eval-okay-float-identity eval-fail-float-add-string eval-fail-float-ceil-range eval-fail-float-compare eval-fail-float-concat eval-fail-float-div-zero eval-fail-float-floor-nan eval-fail-float-floor-precision eval-fail-float-interp eval-okay-tofile eval-fail-tofile-contents eval-fail-tofile-name eval-fail-tofile-name-context eval-fail-tofile-output eval-fail-tofile-whole eval-okay-context-builtins eval-fail-context-adddrv-output eval-fail-context-adddrv-source eval-fail-context-adddrv-two eval-fail-context-append-alloutputs eval-fail-context-append-hash eval-fail-context-append-key eval-fail-context-append-output-ctx eval-fail-context-append-outputs eval-fail-context-getattr eval-fail-context-hasattr eval-fail-context-hascontext-path eval-fail-context-hashstring eval-fail-context-listtoattrs eval-fail-context-removeattrs eval-okay-int-limits eval-fail-int-overflow-add eval-fail-int-overflow-sub eval-fail-int-overflow-neg eval-fail-int-overflow-mul eval-fail-int-overflow-mul-min eval-fail-int-overflow-square eval-fail-int-overflow-div eval-fail-int-overflow-uncaught eval-okay-derivation eval-okay-derivation-fixed-output eval-fail-derivation-fixed-bin eval-fail-derivation-fixed-outputs eval-fail-derivation-hash-base16-digit eval-fail-derivation-hash-base64-digit eval-fail-derivation-hash-empty eval-fail-derivation-hash-length eval-fail-derivation-hash-mode eval-fail-derivation-hash-nix32-digit eval-fail-derivation-hash-nix32 eval-fail-derivation-hash-prefix eval-fail-derivation-hash-sri-long eval-fail-derivation-hash-sri-short eval-fail-derivation-hash-type eval-fail-derivation-hash-untyped refuse-derivation-hash-blake3 refuse-derivation-hash-git refuse-derivation-hash-text eval-okay-derivation-context eval-okay-derivation-escapes eval-okay-derivation-nulls eval-okay-derivation-equality eval-okay-tostring-lists eval-okay-derivation-deep eval-fail-path-plus-context eval-okay-remembered-set eval-okay-deep-equality eval-okay-big-operations eval-okay-paths eval-okay-coerce-sets eval-okay-hashstring"
MODES="limit:0 limit:1 period:2 period:3 both:4 reserve:1 mask:4 mature:1"
MATURE_FIXTURES="eval-okay-tryeval-mature eval-fail-catattrs-name-context eval-fail-context-adddrv-output
eval-fail-attrpos-order eval-okay-derivation-context eval-okay-big-constants"
PLAIN_FIXTURES="eval-okay-mature-collection"
# applies <mode> <fixture>: whether the fixture runs in the mode
applies() {
    case $1 in period:*|both:*|mature:*) case " $PLAIN_FIXTURES " in *" $2 "*) return 1 ;; esac ;; esac
    case $1 in mature:*) case " $(echo $MATURE_FIXTURES) " in *" $2 "*) return 0 ;; *) return 1 ;; esac ;; esac
    return 0
}
# b01: S = L - 1, canonical; b03: R's bit 255; b04: SHA-512's input spills
# into a block of padding (240 bytes), and -A; b06: A with no x; b08: R = p +
# 2, not on the list; b25-b27: S + L, L, a top bit; b30, b31: the lists;
# b51: A = p (both rules, the first wins); b58: A = p + 2; key2-b00: valid,
# the second key, A's sign bit the other way from the b-lines' key;
# speccheck-3: mixed order, valid; -8 and -10: "negative zero", R and A
SIG_LINES="b01-ok-112 b01-s-L-1 b03-ok-175 b03-r-sign b04-ok-176 b04-a-neg b06-a-y2 b08-ok-122 b08-r-p+2
b25-s+L b26-s-L b27-s-top20 b30-r-small0 b31-a-small0 b51-a-small5 b58-a-p+2 key2-b00-ok-111 speccheck-3
speccheck-8 speccheck-10"
SRCS=$(grep -v '^#' target/vm/c/SOURCES)           # link order: main.c first
WORK=$(mktemp -d)
BUDGET=500000000
export A2MIN_VAR_TEST_VAR=foo                       # as Nix's tests/functional/lang.sh
export A2MIN_PRINT=1                                # the VM prints too (print.c), in every mode: held to a2min
# The card's halves at 512 KB, the size every fixture here was written against:
# filling one is cheap, which is what the mature mutations need (a2min's
# default, 8 MB, is the scoreboard's).
export A2MIN_CARD_HALF=0x80000
# Slot 7 set to Your Card and empty, as the IIgs ships, its floating bus
# reading $A2 -- a '"' under the video scanner, the card's ID -- on every read:
# the VM must still find the card in slot 4 (card.c card_echoes).
export A2MIN_FLOAT_SLOT=7
trap 'rm -rf "$WORK"' EXIT

mkdir -p "$WORK/orig" "$WORK/src"
for f in $SRCS; do cp "target/vm/c/$f" "$WORK/orig/"; done
cp target/vm/c/*.h "$WORK/orig/"                   # vm.h, opcodes.h, prims.h, ...
for t in $FIXTURES; do
    "$NBC" "tests/fixtures/$t.nix" -o "$WORK/$t.nbc" || { echo "cannot compile $t" >&2; exit 1; }
done
# SIG_LINES, in their files' order, and their verdicts
: > "$WORK/sig.vec"; : > "$WORK/sig.exp"
for v in tests/sig/*.vec; do
    paste -d '\n' <(grep -v '^#' "$v") "${v%.vec}.exp" | paste - - | while IFS=$'\t' read -r line verdict; do
        case " $(echo $SIG_LINES) " in *" ${line%% *} "*) echo "$line" >> "$WORK/sig.vec"; echo "$verdict" >> "$WORK/sig.exp" ;; esac
    done
done
[ "$(wc -l < "$WORK/sig.exp")" -eq "$(echo $SIG_LINES | wc -w)" ] || { echo "SIG_LINES: a label not in tests/sig" >&2; exit 1; }

# The Ed25519 lines with no card: 0 if every verdict is the .exp's
sig_ok() {
    A2MIN_NO_CARD=1 "$A2MIN" --sig "$WORK/cvm.omf" "$WORK/sig.vec" 2>/dev/null | cmp -s - "$WORK/sig.exp"
}

# One fixture in one mode: 0 if the VM gives the right answer.
run_one() {
    local mode=$1 t=$2 got want mnt="/pwd/lang=$PWD/tests/fixtures"
    case $t in refuse-gsos-*) mnt="" ;; esac   # GS/OS as the scoreboard has it (GSOS.md)
    want=$(tr -d '\n' < "tests/fixtures/$t.exp")
    case $mode in
        limit:*)  got=$(A2MIN_MOUNT="$mnt" A2MIN_RSET_LIMIT=${mode#*:} A2MIN_BUDGET=$BUDGET "$A2MIN" \
                        --run-nbc "$WORK/cvm.omf" "$WORK/$t.nbc" 2>&1 | sed -n 's/^result: //p; /^error: /p') ;;
        period:*) got=$(A2MIN_MOUNT="$mnt" A2MIN_GC_PERIOD=${mode#*:} A2MIN_BUDGET=$BUDGET "$A2MIN" \
                        --run-nbc-gc-stress "$WORK/cvm.omf" "$WORK/$t.nbc" 2>&1 | sed -n 's/^result: //p; /^error: /p') ;;
        both:*)   got=$(A2MIN_MOUNT="$mnt" A2MIN_GC_PERIOD=${mode#*:} A2MIN_RSET_LIMIT=1 A2MIN_BUDGET=$BUDGET "$A2MIN" \
                        --run-nbc-gc-stress "$WORK/cvm.omf" "$WORK/$t.nbc" 2>&1 | sed -n 's/^result: //p; /^error: /p') ;;
        reserve:*) got=$(A2MIN_MOUNT="$mnt" A2MIN_RESERVE_STRESS=${mode#*:} A2MIN_BUDGET=$BUDGET "$A2MIN" \
                        --run-nbc "$WORK/cvm.omf" "$WORK/$t.nbc" 2>&1 | sed -n 's/^result: //p; /^error: /p') ;;
        mask:*)   got=$(A2MIN_MOUNT="$mnt" A2MIN_VERB_MASK=${mode#*:} A2MIN_BUDGET=$BUDGET "$A2MIN" \
                        --run-nbc "$WORK/cvm.omf" "$WORK/$t.nbc" 2>&1 | sed -n 's/^result: //p; /^error: /p') ;;
        mature:*) got=$(A2MIN_MOUNT="$mnt" A2MIN_GC_PERIOD=4 A2MIN_RSET_LIMIT=1 A2MIN_MATURE_STRESS=${mode#*:} \
                        A2MIN_BUDGET=$BUDGET "$A2MIN" \
                        --run-nbc-gc-stress "$WORK/cvm.omf" "$WORK/$t.nbc" 2>&1 | sed -n 's/^result: //p; /^error: /p') ;;
    esac
    [ "$got" = "$want" ]
}

# ORCA/C compiles each source to an object of its own, and a mutation
# changes one file: the baseline compiles them all into $WORK/obj, a mutation
# only its own file, linked with the baseline's others (measured: 9.5 s of
# compiling per mutation down to 0.2-1.8 s). A header changes everything.
# The steps are orcabuild's.
build() {
    local changed=${1:-} s n d objs=""
    rm -rf "$WORK/stage"
    mkdir -p "$WORK/stage" "$WORK/obj"
    : > "$WORK/build.log"
    for s in $SRCS; do
        n=${s%.c}
        if [ -z "$changed" ]; then d="$WORK/obj"
        elif [ "$changed" = "$s" ] || [ "${changed%.h}" != "$changed" ]; then d="$WORK/stage"
        else objs="$objs $WORK/obj/$n"; continue
        fi
        orcacc -O -d "$d" -o "$n" "$WORK/src/$s" >> "$WORK/build.log" 2>&1 || return 1
        objs="$objs $d/$n"
    done
    # shellcheck disable=SC2086
    orcalink -d "$WORK/stage" -o cvm $objs >> "$WORK/build.log" 2>&1 || return 1
    cp "$WORK/stage/cvm" "$WORK/cvm.omf"           # the load file a2min launches (plan 2)
}

# The baseline: every fixture in every mode, each fixture timed, so that the
# mutations can run the cheap ones first (ORDER). 0 = right everywhere, 1 =
# something was wrong, 2 = did not build.
ORDER=""
baseline() {
    local t mode t0 costs=""
    build || return 2
    for t in $FIXTURES; do
        t0=$(date +%s%N)
        for mode in $MODES; do applies "$mode" "$t" || continue; run_one "$mode" "$t" || return 1; done
        costs="$costs$(( ($(date +%s%N) - t0) / 1000000 )) $t
"
    done
    ORDER=$(printf '%s' "$costs" | sort -n | cut -d' ' -f2 | tr '\n' ' ')
    sig_ok || return 1
    return 0
}

# A mutated VM: the same checks as the baseline, in the order that finds a
# wrong answer soonest. First every fixture in the first mode (a plain run),
# cheapest first: most mutations break a plain run, and one costs a seventh
# of the fixture's whole suite. Then the other modes, fixture by fixture,
# cheapest first: a collector bug shows under stress, often in the first
# fixture. 0 = right everywhere, 1 = caught, 2 = did not build.
run_suite() {
    local first=${MODES%% *} rest=${MODES#* } t mode
    build "$1" || return 2
    for t in $ORDER; do run_one "$first" "$t" || return 1; done
    for t in $ORDER; do
        for mode in $rest; do applies "$mode" "$t" || continue; run_one "$mode" "$t" || return 1; done
    done
    return 0
}

fresh() { rm -rf "$WORK/src"; cp -r "$WORK/orig" "$WORK/src"; }

pass=0
fail=0

# mutate <name> <file> <sed-expression>
# A pattern that does not match is a FAILURE, not a skip: an inert mutation
# would report "caught" forever while testing nothing. One that does not build
# is a failure too -- it would be caught for the wrong reason.
mutate() {
    local name="$1" file="$2" expr="$3"
    case "$name" in *"${MUTATION_ONLY:-}"*) ;; *) return ;; esac
    fresh
    sed -i "$expr" "$WORK/src/$file"
    if cmp -s "$WORK/orig/$file" "$WORK/src/$file"; then
        printf '  %-52s PATTERN MISS -- update this script\n' "$name"
        fail=$((fail + 1)); return
    fi
    run_suite "$file"
    case $? in
        0) printf '  %-52s SURVIVED -- the test is decorative!\n' "$name"; fail=$((fail + 1)) ;;
        2) printf '  %-52s DID NOT BUILD -- fix the mutation\n' "$name"; fail=$((fail + 1)) ;;
        *) printf '  %-52s caught\n' "$name"; pass=$((pass + 1)) ;;
    esac
}

# mutate_sig <name> <file> <sed-expression>: as mutate, held to the Ed25519
# lines instead of the fixtures
mutate_sig() {
    local name="$1" file="$2" expr="$3"
    case "$name" in *"${MUTATION_ONLY:-}"*) ;; *) return ;; esac
    fresh
    sed -i "$expr" "$WORK/src/$file"
    if cmp -s "$WORK/orig/$file" "$WORK/src/$file"; then
        printf '  %-52s PATTERN MISS -- update this script\n' "$name"
        fail=$((fail + 1)); return
    fi
    if ! build "$file"; then
        printf '  %-52s DID NOT BUILD -- fix the mutation\n' "$name"; fail=$((fail + 1))
    elif sig_ok; then
        printf '  %-52s SURVIVED -- the test is decorative!\n' "$name"; fail=$((fail + 1))
    else
        printf '  %-52s caught\n' "$name"; pass=$((pass + 1))
    fi
}

echo "=== mutation testing the collector (remembered set, object sizes, reserves) ==="
echo "Baseline: the fixtures must pass in every mode on the unmutated VM."
fresh
baseline
case $? in
    0) echo "  baseline passes" ;;
    2) echo "  BASELINE DID NOT BUILD" >&2; cat "$WORK/build.log" >&2; exit 1 ;;
    *) echo "  BASELINE FAILED -- fix the VM before mutation testing." >&2; exit 1 ;;
esac
echo

mutate "the forcing fast path leaves an INDIRECT unfollowed" vm.h \
       's/^#define NEEDS_FORCE(t)  ((uint8_t)((t) - T_THUNK) < 4 \&\& (t) != T_LAMBDA)$/#define NEEDS_FORCE(t)  ((t) == T_THUNK)/'

mutate "DEREF takes a mature pointer for its own view" vm.h \
       's/^#define DEREF(p)  ((HI16(p) \& 0x8000U) ? (p) : deref(p))$/#define DEREF(p)  ((HI16(p) | 0x8000U) ? (p) : deref(p))/'

mutate "== of two INTs compares their low words only" run.c \
       's/^                push_bool(((uint32_t \*)PAYLOAD(a))\[0\] == ((uint32_t \*)PAYLOAD(b))\[0\] \&\&$/                push_bool(((uint32_t *)PAYLOAD(a))[0] == ((uint32_t *)PAYLOAD(b))[0] || 0 \&\&/'

mutate "two INTs of different signs order by their bits" data.c \
       's/^    if ((x\[7\] ^ y\[7\]) \& 0x80) return x\[7\] \& 0x80 ? 0 : 2;$//'

mutate "two INTs order by their high words only" data.c \
       's/^    if (xw != yw) return xw < yw ? 0 : 2;\n    return 1;$//; /^    xw = ((const uint32_t \*)x)\[0\]; yw = ((const uint32_t \*)y)\[0\];$/,+1 d'

mutate "+ of two INTs is not checked for overflow" run.c \
       's/^                if (op == OP_ADD) r = add_checked(INTVAL(a), INTVAL(b));$/                if (op == OP_ADD) r = INTVAL(a) + INTVAL(b);/'

mutate "toString's digit count stops one subtraction short" strings.c \
       's/^            for (d = .0.; w >= p\[k\]; ++d) w -= p\[k\];$/            for (d = '"'"'0'"'"'; w > p[k]; ++d) w -= p[k];/'

mutate "toString prints the leading zeros" strings.c \
       's/^            if (d != .0. || started) { buf\[n++\] = d; started = 1; }$/            if (d != '"'"'0'"'"' || started || 1) { buf[n++] = d; started = 1; }/'

mutate "toString takes 2^32 into the 32-bit digits" strings.c \
       's/^    if (u <= 0xFFFFFFFFUL) {$/    if (u <= 0x1FFFFFFFFULL) {/'

mutate "a sorted insertion searches the wrong half" prims.c \
       's/^        if (c == 2) hi = mid;                   \/\* existing > new: it goes before \*\/$/        if (c != 2) hi = mid;/'

mutate "a sorted insertion keeps a later duplicate" prims.c \
       's/^        if (c == 1) return;                     \/\* first occurrence wins \*\/$/        if (c == 1) break;/'

mutate "the root stack is the old 192, under the C stack's depth" vm.h \
       's/^#define RSTACK_N   320$/#define RSTACK_N   192/'

mutate "the force stack is the old 128, under the C stack's depth" vm.h \
       's/^#define FSTACK_N   256$/#define FSTACK_N   128/'

mutate "a constant is laid past the image bank's free room" main.c \
       's/^    if ((uint16_t)(APPLY_CODE_OFF - konst) < size) return alloc(size);$//'

mutate "a store into a mature field is not recorded" data.c \
       's/    if (IS_YOUNG(v)) remember(c, off);//'

mutate "a mature thunk's update is not recorded" run.c \
       's/        if (IS_YOUNG(y)) remember(th, yoff);//'

mutate "a recorded field is not evacuated" gc.c \
       's/        e->val = IS_YOUNG(p) ? evac(p) : 0;/        e->val = 0;/'

mutate "a recorded field is not written back" gc.c \
       's/        card_write_at(PBITS(e->obj) + e->off, \&t, 4);/        (void)t;/'

# Mature space (HEAP.md "Collecting mature space"): each root the card's MARK
# must rewrite, its window table, its trigger, and the two full-set paths that
# hold a mature object across a collection.
mutate "a mature collection forgets the value stack" gc.c \
       '/^    XFER(vstack, 4 \* vsp);$/d'

mutate "a mature collection forgets env" gc.c \
       '/^    XFER(\&env, 4);$/d'

mutate "a mature collection forgets the root stack" gc.c \
       '/^    XFER(rstack, 4 \* rsp);$/d'

mutate "a mature collection forgets the force stack" gc.c \
       '/^    XFER(fstack, 4 \* fstack_n);$/d'

mutate "a mature collection forgets the catch frames" gc.c \
       's/^    for (i = 0; i < catch_n; ++i) XFER(/    for (i = 0; i < 0; ++i) XFER(/'

mutate "a mature collection forgets the constant table" gc.c \
       '/^    XFER(ctab_pool, 4 \* cnext);$/d'

mutate "a mature collection forgets the import memo" gc.c \
       '/^    XFER(imports, 4 \* nchunks);$/d'

mutate "a mature collection forgets drv_table" gc.c \
       '/^    XFER(\&drv_table, 4);$/d'

mutate "a mature collection does not read its roots back" gc.c \
       '/^    roots_xfer(at, 0);$/d'

mutate "a mature collection keeps the window table" gc.c \
       '/^    windows_turnover();$/d'

mutate "the card's half fills and nothing collects it" gc.c \
       's/^    if (card_end - card_next < MATURE_MARGIN) gc_mature();$/    if (0) gc_mature();/'
# The half's size a constant again, and a bigger one than the card has: the VM
# never collects in time, and a 512 KB half fills (HEAP.md "Long lists", step 0).
mutate "the VM assumes an 8 MB half" card.c \
       's/^            card_half = card_geometry();$/            card_half = 0x00800000UL;/'
# A mature list past WINDOW_MAX is read through its header, never viewed
# (HEAP.md "Long lists", step 1): forcing it, its tag, its length.
mutate "force_top views a mature list" run.c \
       's/^            p = deref_or_hdr(peek(), \&hd);$/            p = deref(peek()); hd.tag = 0;/'
mutate "a mature thunk's header read as a value's" data.c \
       's/^    return v ? v->tag : hd.tag;$/    return hd.tag == T_THUNK ? T_LIST : hd.tag;/'
mutate "length views its list" prims.c \
       's/^    (void)force_pop_list(\&n);$/    { obj_t *o_, *v_ = force_pop_as(T_LIST, \&o_); n = AUX16(v_); }/'
# Copied with list_copy, walked with list_elem, and the window ring turned
# over between elements where no view is held (HEAP.md "Long lists", step 1).
mutate "tail views a mature list" prims.c \
       's/^    l = DEREF_OR_LIST_HDR(peek(), \&h); .*$/    l = deref(peek()); h.tag = 0;/'
mutate "++ copies through a view" prims.c \
       's/^    b = DEREF_OR_LIST_HDR(vstack\[vsp - 1\], \&hb);$/    view_two(\&a, \&b); ha.tag = hb.tag = 0;/;s/^    a = DEREF_OR_LIST_HDR(vstack\[vsp - 2\], \&ha);$//'
mutate "concatLists' sum never turns the ring" prims.c \
       's/^        windows_maybe(); *\/\* no view held: each sublist.*$//'
mutate "concatLists' copy never turns the ring" prims.c \
       's/^        windows_maybe();$//'
mutate "deep_force_top never turns the ring" data.c \
       's/^        windows_maybe(); *\/\* no view held: each element.*$//'
# genList and map past one batch: the list nulled before a collection can see
# it, each element in through the barrier, and the batched path taken at all.
mutate "a batched list's slots not nulled" prims.c \
       's/^    rpush(list_alloc_null(n)); .*$/    rpush(list_alloc(n));/'
mutate "a store into the promoted list without the barrier" data.c \
       's/^    store_field(rstack\[r\], (uint16_t)(4 + 4 \* i), v); .*$/    if (IS_RAM(rstack[r])) ELEMS(rstack[r])[i] = v; else card_write_at(PBITS(rstack[r]) + (uint16_t)(4 + 4 * i), \&v, 4);/'
mutate "the batched path never taken" prims.c \
       's/^    if (n > ONE_RESERVE([0-9]*)) {$/    if (n > 0xFFFFU) {/'
# filter, partition, concatMap and catAttrs past what the value stack stages:
# the buffer cut to the length kept, concatMap's young lists in through the
# barrier, and the buffers taken at all. (filter's, partition's and catAttrs'
# stores need no barrier: what they keep is older than the buffer, so a
# collection that promotes the buffer promotes it too.)
mutate "filter's answer keeps the buffer's length" prims.c \
       's/^    if (k == n) return rstack\[r\];$/    return rstack[r];/'
mutate "concatMap stores without the barrier" prims.c \
       's/^        if (!staged) list_put(b + 2, i, pop());$/        if (!staged) { lo = pop(); if (IS_RAM(rstack[b + 2])) ELEMS(rstack[b + 2])[i] = lo; else card_write_at(PBITS(rstack[b + 2]) + (uint16_t)(4 + 4 * i), \&lo, 4); }/'
mutate "concatMap stages on the value stack again" prims.c \
       's/^    if (!(staged = STAGE_FITS(n, 0))) buffer_push(n);   \/\* b + 2: the mapped lists \*\/$/    staged = 1;/'
mutate "partition stages on the value stack again" prims.c \
       's/^    if (!STAGE_FITS(n, 1)) { partition_buffered(b, n); return; }$//'

mutate "store_field holds its mature object across a collection" data.c \
       's/rpush(c); push(v); gc_collect(); v = pop(); c = rpop();/push(v); gc_collect(); v = pop();/'

mutate "a thunk update holds its mature thunk across a collection" run.c \
       's/++ST_BARRIER; rpush(th); push(v); gc_collect(); v = pop(); th = rpop();/++ST_BARRIER; push(v); gc_collect(); v = pop();/'

mutate "store_field ignores a full set" data.c \
       's/    if (IS_YOUNG(v) \&\& rs_full()) {/    if (0) {/'

mutate "a thunk update ignores a full set" run.c \
       's/        if (IS_YOUNG(y) \&\& rs_full()) {/        if (0) {/'

mutate "an empty list is 4 bytes" data.c \
       's/alloc(n ? 4 + 4 \* n : 8)/alloc(4 + 4 * n)/'

mutate "an empty set is 4 bytes" data.c \
       's/alloc(n ? 4 + 12 \* n + pad : 8)/alloc(4 + 12 * n + pad)/'

# nursery_reserve (vm.h): an operation that allocates in proportion to its
# input collects first if it must. Without the reserve, genList 300 is E_NOMEM
# whenever it starts with less than 13 KB free...
mutate "genList does not reserve" prims.c \
       's/^    nursery_reserve_n(n, 44, 4);                \/\* f is still on the stack: a root \*\///'

# ...and a site that reserves but keeps its operands in C locals across a
# collection reads a forwarded young operand: the right length, the wrong
# contents.
mutate "++ keeps its operands across a collecting reserve" prims.c \
       's/^    nursery_reserve_n(n + i, 4, 4);$/    bo = vstack[vsp - 1]; ao = vstack[vsp - 2]; nursery_reserve_n(n + i, 4, 4);/;s/^    bo = pop(); ao = pop();$/    vsp -= 2;/'

# String + is interpolate(2) (prims.c), which copies each part through a view
# taken AFTER its reserve; a part read without one is a promoted string read
# as if it were in RAM.
mutate "string + copies parts it did not view after its reserve" strings.c \
       '/^    o = str_alloc(len);$/,/^    STRCTX(o, len) = pop();$/ s/^        s = deref(vstack\[at + i\]);$/        s = vstack[at + i];/'

mutate "map keeps its view across a collecting reserve" prims.c \
       's/    if (nursery_reserve_n(n, 32, 4)) l = view_top_as(T_LIST);/    nursery_reserve_n(n, 32, 4);/'

# Paths (BYTECODE.md "Constants"): a PATH has no context word, so the collector
# must size it itself -- the 8-byte default truncates any path longer than 4
# bytes when it is promoted -- and `+` must canonicalise as Nix does.
mutate "a PATH is sized by the 8-byte default" gc.c \
       's/^    case T_PATH:   return n ? round4(n) + 4 : 8;    \/\* no context word (HEAP.md) \*\///'

# String coercion (prims.c coerce_top): "${drv}" is an outPath coercion, and
# concatStringsSep must copy each element's COERCED text -- its first version
# copied the set itself and printed its header bytes.
mutate "outPath does not coerce" strings.c \
       's/^        } else if (find_attr(vo, str_outpath, \&ix, \&f)) {$/        } else if (0) {/'

mutate "concatStringsSep copies the set, not its coercion" strings.c \
       's/^        if (coerce) e = deref_follow(vstack\[at + i\]);$/        if (0) e = deref_follow(vstack[at + i]);/'

# SHA-256 (prims.c prim_hashstring): three paths, each reached by some mode --
# HASH_STREAM only for a mature string (the period modes), sha256.c only with
# the verb masked (mask:4), the digest readout on every card run.
mutate "HASH_STREAM starts a byte late" strings.c \
       's/        if (!card_sha256_at(PBITS(so) + 4, n, dig))/        if (!card_sha256_at(PBITS(so) + 5, n, dig))/'

mutate "SHA-256 on the CPU pads the wrong length" sha256.c \
       's/    uint32_t bits = (uint32_t)n << 3; /    uint32_t bits = (uint32_t)n << 2; /'

mutate "the digest is read from the wrong slot" vm.h \
       's/^#define card_sha256(s, n, o)    card_hash((s), (n), (o), 0)$/#define card_sha256(s, n, o)    card_hash((s), (n), (o), 3)/'

mutate "path + keeps .. components" data.c \
       's/        if (len == 2 \&\& PCH(start) == '"'"'.'"'"' \&\& PCH(start + 1) == '"'"'.'"'"') {/        if (0) {/'

# Derivations (docs/DERIVATION.md): each rule the host was measured to follow,
# broken. Every one of these gives a well-formed store path -- only the host's
# own answer in the .exp tells it is the wrong one.
mutate "system is escaped like the builder" derivation.c \
       's/^    put_str(k, PAIR_VAL(d, d->sys), 0); /    put_str(k, PAIR_VAL(d, d->sys), 1); /'

mutate "a tab is not escaped" derivation.c \
       's/ || c == .\\t.) {$/) {/'

mutate "an output does not replace an attribute of its name" derivation.c \
       's/^            if (c == 1) ++i;$//'

mutate "__contentAddressed = false goes into the environment" derivation.c \
       's/^    if (IS_LIT(nm, "__contentAddressed")) return K_CA;$//'

mutate "a second output's path has no -<output> suffix" derivation.c \
       's/ol = IS_LIT(ov, "out") ? 0 : AUX16(ov);/ol = 0;/'

mutate "the .drv is hashed from the masked ATerm" derivation.c \
       's/^    d.masked = 0;$//'

mutate "__ignoreNulls keeps nulls" derivation.c \
       's/            if (deref(peek())->tag == T_NULL) { vsp -= 2; continue; }/            if (0) { vsp -= 2; continue; }/'

mutate "toString puts a space after an empty list" strings.c \
       's/        space = i + 1 < n \&\& !(v->tag == T_LIST \&\& AUX16(v) == 0);/        space = i + 1 < n;/'

mutate "a store path is read from P0, the digest" vm.h \
       's/^#define card_storepath(s, n, o) card_hash((s), (n), (o), 3)$/#define card_storepath(s, n, o) card_hash((s), (n), (o), 0)/'

mutate "the CPU does not fold the store-path hash" sha256.c \
       's/^    for (i = 20; i < 32; ++i) f\[i - 20\] ^= dig\[i\];$//'

mutate "two derivations compare as sets" derivation.c \
       's/    if (is_drv(rstack\[base\]) \&\& is_drv(rstack\[base + 1\]) \&\&/    if (0 \&\&/'

# String context (DERIVATION.md "String context"): every operation that builds
# a string from strings carries their contexts, or a dependent derivation loses
# an input and gets a well-formed, wrong path. eval-okay-derivation-context
# reaches its input through each operation; each mutation drops one.
mutate "interpolation drops the parts' contexts" strings.c \
       's/^    push(ctx_join(at, n));                      \/\* a root while the result is reserved \*\/$/    push(0);/'

mutate "a union keeps only the first context" strings.c \
       's/^        if (x) break;                           \/\* a second list: merge \*\/$/        if (x) continue;/'

mutate "concatStringsSep drops the separator's context" strings.c \
       's/    if (!coerce \&\& (hasctx || CTX(deref(rstack\[b\])))) {/    if (!coerce \&\& hasctx) {/'

mutate "substring drops the context" strings.c \
       's/^    STRCTX(r, end - start) = CTX(s);$//'

mutate "baseNameOf drops the context" strings.c \
       's/^    if (s->tag == T_STRING) STRCTX(r, last - start + 1) = CTX(s);   \/\* a string.s context stays \*\/$//'

mutate "dirOf's \".\" and \"/\" drop the context" strings.c \
       's/^    if (!x) { push(st); return; }$/    { push(st); return; }/'

mutate "inputs are hashed by path, not modulo hash" derivation.c \
       's/d->replaced ? KEY_HEX : KEY_DRV/d->replaced ? KEY_DRV : KEY_DRV/'

mutate "an input's modulo hash ignores its own inputs" derivation.c \
       's/^    } else if (hasdrv) {                        \/\* the modulo hash for dependents: \*\/$/    } else if (0) {/'

mutate "the .drv's path names no references" derivation.c \
       's/^    put_refs(\&k, \&d);                           \/\* "text:<every input .drv and source>" \*\/$//'

# A .drv in a string ("=<drv>"): its whole closure, every .drv with all its
# outputs and as a source too (eval-okay-derivation-deep, the host's answers).
mutate "a closure's .drv is not a source" derivation.c \
       's/^        ctx_insert(base, vstack\[cb + i\]);$//'

mutate "a closure's .drv brings only one output" derivation.c \
       's/ctx_insert(base, ctx_piece(0, list_elem(rstack\[rsp - 2\], j, m), rstack\[rsp - 1\], 0, CTX_REST));/ctx_insert(base, ctx_piece(0, list_elem(rstack[rsp - 2], 0, m), rstack[rsp - 1], 0, CTX_REST));/'

mutate "the closure stops at the named .drv" derivation.c \
       's/^            l = ELEMS(deref(drv_entry(p, m)))\[DT_INS\];$/            l = 0;/'

mutate "a derivation records no inputs for a later closure" derivation.c \
       's/^    ELEMS(e)\[DT_INS\] = vstack\[d.ctx\];$/    ELEMS(e)[DT_INS] = 0;/'

mutate "path + a string with context is allowed" run.c \
       's/^            if (b->tag == T_STRING \&\& STRCTX(b, AUX16(b))) type_err();.*$//'

# Fixed outputs (DERIVATION.md "Fixed outputs"): the path, the ATerm's fields
# and the modulo hash, each from the declared hash; then Nix's reading of the
# hash, rule by rule. Most of these give a well-formed path; the eval-fail
# fixtures catch the ones that would accept what Nix rejects.
mutate "a fixed output's path is input-addressed" derivation.c \
       's/^    if (d.fixed != 0xFFFF) {                    \/\* makeFixedOutputPath: from the hash, never the ATerm \*\/$/    if (0) {/'

mutate "a sha256 NAR output is not a source path" derivation.c \
       's/^        if (d.falgo == HA_SHA256 \&\& d.fmeth == FM_NAR) {$/        if (0) {/'

mutate "recursive is flat" derivation.c \
       's/^    if (IS_LIT(s, "nar") || IS_LIT(s, "recursive")) return FM_NAR;$/    if (IS_LIT(s, "nar") || IS_LIT(s, "recursive")) return FM_FLAT;/'

mutate "the r: of a NAR hash is dropped" derivation.c \
       's/^    if (d->fmeth == FM_NAR) put(k, "r:", 2);$//'

mutate "the fixed hash is printed as 32 bytes" derivation.c \
       's/^    put_hex(k, d->fh, ha_size(d->falgo));$/    put_hex(k, d->fh, 32);/'

mutate "the ATerm has no fixed-output fields" derivation.c \
       's/^        if (d->fixed == 0xFFFF) {$/        if (1) {/'

mutate "a fixed output's modulo hash is its ATerm's" derivation.c \
       's/^    if (d.fixed != 0xFFFF) {                    \/\* a fixed output.s modulo hash: the hash and \*\/$/    if (0) {/'

mutate "a fixed output's modulo hash leaves out its path" derivation.c \
       's/^        put(\&k, STRBYTES(d.path\[0\]), AUX16(d.path\[0\]));$//'

mutate "a fixed output may have another output" derivation.c \
       's/^        if (d.no != 1 || !IS_LIT(deref(OUT_NAME(\&d, 0)), "out")) type_err();$/        if (!IS_LIT(deref(OUT_NAME(\&d, 0)), "out")) type_err();/'

mutate "a fixed output's one output may have any name" derivation.c \
       's/^        if (d.no != 1 || !IS_LIT(deref(OUT_NAME(\&d, 0)), "out")) type_err();$/        if (d.no != 1) type_err();/'

mutate "outputHashAlgo is ignored" derivation.c \
       's/^            { s = deref(peek()); d.falgo = hash_algo(STRBYTES(s), AUX16(s)); }$/            { s = deref(peek()); }/'

mutate "an unknown outputHashAlgo is an error" derivation.c \
       's/^            { s = deref(peek()); d.falgo = hash_algo(STRBYTES(s), AUX16(s)); }$/            { s = deref(peek()); if (!(d.falgo = hash_algo(STRBYTES(s), AUX16(s)))) type_err(); }/'

mutate "blake3 is an unknown algorithm" derivation.c \
       's/^    if (IS_BYTES(p, n, "blake3")) err_exit(E_UNSUP);$//'

mutate "text and git are flat" derivation.c \
       's/^    if (IS_LIT(s, "text") || IS_LIT(s, "git")) err_exit(E_UNSUP);$/    if (IS_LIT(s, "text") || IS_LIT(s, "git")) return FM_FLAT;/'

mutate "an empty hash needs no algorithm" derivation.c \
       's/^        if (d->falgo == HA_NONE) type_err();$//'

mutate "the hash and outputHashAlgo need not agree" derivation.c \
       's/^        if (d->falgo != HA_NONE \&\& d->falgo != a) type_err();$//'

mutate "an unknown prefix falls back to outputHashAlgo" derivation.c \
       's/^        if ((a = hash_algo(p, i)) == HA_NONE) type_err();$/        if ((a = hash_algo(p, i)) == HA_NONE) a = d->falgo;/'

mutate "an SRI hash is read by its length" derivation.c \
       's/^    } else if (sri || n == (sz + 2) \/ 3 \* 4) {$/    } else if (n == (sz + 2) \/ 3 * 4) {/'

mutate "base16 is lower case only" derivation.c \
       's/^    if (c >= .A. \&\& c <= .F.) return (uint8_t)(c - .A. + 10);$//'

mutate "base16 takes any character" derivation.c \
       's/^            if ((v = hex_digit(p\[i\])) == 16) type_err();$/            v = hex_digit(p[i]);/'

mutate "nix32 is read from the front" derivation.c \
       's/!= p\[n - 1 - j\]; ++v) ;$/!= p[j]; ++v) ;/'

mutate "nix32 takes any character" derivation.c \
       's/^            if (v == 32) type_err();$//'

mutate "nix32 ignores bits past the hash" derivation.c \
       's/^                    if (i == sz) type_err();$//'

mutate "Base64 does not stop at =" derivation.c \
       's/^        for (i = j = 0, t = 0; i < n \&\& p\[i\] != .=.; ++i) {$/        for (i = j = 0, t = 0; i < n; ++i) {/'

mutate "Base64 takes any character" derivation.c \
       's/^            if ((v = b64_digit(p\[i\])) == 64) type_err();$/            v = b64_digit(p[i]);/'

mutate "Base64 may be short" derivation.c \
       's/^        if (j != sz) type_err();$//'

# builtins.toFile: a text store path from the contents and their references
# (eval-okay-tofile, the host's answers), each rule broken.
mutate "a toFile path has no references" derivation.c \
       '/^void prim_tofile/,/^}/ s/^        put(\&k, ":", 1);$//'

mutate "toFile takes an output in its contents" derivation.c \
       's/^        if (STRBYTES(e)\[0\] != .\/.) type_err();  \/\* "may not reference derivations" \*\/$//'

mutate "a closure does not follow a file's references" derivation.c \
       's/^    ELEMS(e)\[DT_INS\] = CTX(deref(vstack\[b - 1\]));$/    ELEMS(e)[DT_INS] = 0;/'

mutate "a toFile path's context is not itself" derivation.c \
       's/^    STRCTX(v, AUX16(v)) = ctx_one("", 0, STRBYTES(v), AUX16(v));$//'

mutate "toFile takes a name with a context" derivation.c \
       '/^void prim_tofile/,/^}/ s/^    if (CTX(nm)) type_err();                    \/\* forceStringNoCtx \*\/$//'

# The context builtins and the names that may not carry a context
# (eval-okay-context-builtins and the eval-fail-context-* fixtures, the host's
# answers): each rule, broken.
mutate "hasContext is always false" strings.c \
       's/^    push(CTX(s) ? obj_true : obj_false);$/    push(CTX(s) \&\& 0 ? obj_true : obj_false);/'

mutate "unsafeDiscardStringContext keeps the context" strings.c \
       's/^    if (CTX(deref(peek()))) vstack\[vsp - 1\] = str_with_ctx(peek(), 0);$//'

mutate "unsafeDiscardOutputDependency keeps the =" strings.c \
       's/^        if (STRBYTES(deref(e))\[0\] == .=.) ctx_insert(base, ctx_piece(0, 0, e, 1, CTX_REST));$/        if (STRBYTES(deref(e))[0] == 0x3D) ctx_insert(base, ctx_piece(0, 0, e, 0, CTX_REST));/'

mutate "addDrvOutputDependencies takes an output" strings.c \
       's/^    if (p\[0\] == .!. || !is_drv_name(p, m)) type_err();$/    if (!is_drv_name(p, m)) type_err();/'

mutate "addDrvOutputDependencies takes a plain source" strings.c \
       's/^    if (p\[0\] == .!. || !is_drv_name(p, m)) type_err();$/    if (p[0] == 0x21) type_err();/'

mutate "addDrvOutputDependencies takes two elements" strings.c \
       's/^    if (!x || AUX16(deref(x)) != 1) type_err();         \/\* "must have exactly one element" \*\/$/    if (!x) type_err();/'

mutate "getContext drops path = true" strings.c \
       's/^            else if (STRBYTES(ev)\[0\] != .!.) path = 1;$/            else if (STRBYTES(ev)[0] != 0x21) ;/'

mutate "getContext cuts an output's name" strings.c \
       's/^            else push(ctx_piece(0, 0, e, 1, ko - 2));$/            else push(ctx_piece(0, 0, e, 1, ko - 3));/'

mutate "appendContext takes a key that is no store path" strings.c \
       's/^        if (!is_store_path(STRBYTES(nmv), AUX16(nmv))) type_err();   \/\* "is not a store path" \*\/$//'

mutate "a store path's hash may have any letter" strings.c \
       's/^        if (d == 32) return 0;$//'

mutate "appendContext takes allOutputs of a plain path" strings.c \
       's/^                if (!is_drv_name(STRBYTES(nmv), AUX16(nmv))) type_err();$//'

mutate "appendContext takes outputs of a plain path" strings.c \
       's/^            if (m \&\& !is_drv_name(STRBYTES(nmv), AUX16(nmv))) type_err();$//'

mutate "appendContext takes an output name with a context" strings.c \
       '/^void prim_appendcontext/,/^}/ s/^                if (CTX(v)) type_err();         \/\* forceStringNoCtx \*\/$//'

mutate "appendContext drops the string's own context" strings.c \
       's/^    x = CTX(deref(vstack\[b0 - 2\]));             \/\* s.s own context joins them \*\/$/    x = 0;/'

mutate "getAttr and hasAttr take a name with a context" prims.c \
       's/^    if (CTX(v)) type_err();                     \/\* forceStringNoCtx: a name has no context \*\/$//'

mutate "removeAttrs takes a name with a context" prims.c \
       '/^static void prim_removeattrs/,/^}/ s/^        if (CTX(e)) type_err();                 \/\* forceStringNoCtx \*\/$//'

mutate "listToAttrs takes a name with a context" prims.c \
       's/^        if (CTX(nm)) type_err();                \/\* forceStringNoCtx \*\/$//'

mutate "hashString takes a type with a context" strings.c \
       '/^uint8_t hash_type/,/^}/ s/^    if (CTX(t)) type_err();                     \/\* forceStringNoCtx \*\/$//'

# Integer overflow (Nix 2.34: an error, never a wrap): each check, broken. The
# limits fixture catches a check that fires too early; the eval-fail fixtures
# one that does not fire.
mutate "a sum's overflow is not checked" prims.c \
       's/^    if (SIGN(x) == SIGN(y) \&\& SIGN(r) != SIGN(x)) err_exit(E_OVERFLOW);$//'

mutate "a difference's overflow is not checked" prims.c \
       's/^    if (SIGN(x) != SIGN(y) \&\& SIGN(r) != SIGN(x)) err_exit(E_OVERFLOW);$//'

mutate "a difference is checked like a sum" prims.c \
       's/^    if (SIGN(x) != SIGN(y) \&\& SIGN(r) != SIGN(x)) err_exit(E_OVERFLOW);$/    if (SIGN(x) == SIGN(y) \&\& SIGN(r) != SIGN(x)) err_exit(E_OVERFLOW);/'

mutate "a negative product may not reach the minimum" prims.c \
       's/^    lim = (a\[7\] ^ b\[7\]) \& 0x80 ? (uint64_t)1 << 63 : ((uint64_t)1 << 63) - 1;$/    lim = ((uint64_t)1 << 63) - 1;/'

mutate "a positive product may reach 2^63" prims.c \
       's/^    lim = (a\[7\] ^ b\[7\]) \& 0x80 ? (uint64_t)1 << 63 : ((uint64_t)1 << 63) - 1;$/    lim = (uint64_t)1 << 63;/'

mutate "a wide product is not checked" prims.c \
       's/^    if (ub > lim \/ ua) err_exit(E_OVERFLOW);$//'

mutate "the fast path takes a 32-bit unsigned operand" prims.c \
       's/^    return x\[3\] \& 0x80 ? (x\[4\] \& x\[5\] \& x\[6\] \& x\[7\]) == 0xFF : (x\[4\] | x\[5\] | x\[6\] | x\[7\]) == 0;$/    return (x[4] | x[5] | x[6] | x[7]) == 0;/'

mutate "the minimum / -1 is not checked" prims.c \
       '/^    if (op != A_MUL) {/,/^    }$/ s/^            err_exit(E_OVERFLOW);$/            ;/'

mutate "unary minus is not checked" run.c \
       's/^        push(new_int(sub_checked(0, INTVAL(a))));   \/\* -x is 0 - x, as in Nix \*\/$/        push(new_int(-INTVAL(a)));/'

mutate "an overflow is a throw tryEval catches" prims.c \
       's/^    if (SIGN(x) == SIGN(y) \&\& SIGN(r) != SIGN(x)) err_exit(E_OVERFLOW);$/    if (SIGN(x) == SIGN(y) \&\& SIGN(r) != SIGN(x)) err_exit(E_THROW);/'

mutate "MUL and DIV are not checked at all" run.c \
       's/^    alu_overflow(op, PAYLOAD(a), PAYLOAD(b));$//'

mutate "a float divided by zero is not an error" numbers.c \
       's/^        if (f_eq(y, 0)) err_exit(E_DIVZERO);$//'

mutate "a float zero divisor is tested by its bits" numbers.c \
       's/^        if (f_eq(y, 0)) err_exit(E_DIVZERO);$/        if (y == 0) err_exit(E_DIVZERO);/'

mutate "unary minus of a float flips its sign" numbers.c \
       's/^    default:     r = f_sub(0, x);$/    default:     r = x ^ 0x8000000000000000ULL;/'

mutate "a NaN equals everything" numbers.c \
       's/^    return 3;$/    return 1;/'

mutate "a top-level float compares by pointer" run.c \
       's/^            if (a->tag == T_FLOAT || b->tag == T_FLOAT) { push_bool(num_cmp(a, b) == 1); break; }$//'

mutate "an INT never equals a FLOAT inside a value" data.c \
       's/^    if (av->tag == T_FLOAT || bv->tag == T_FLOAT) return num_cmp(av, bv) == 1;   \/\* 1 == 1.0 \*\/$//'

mutate "lists of floats are not ordered" data.c \
       's/^    if (a->tag == T_FLOAT || b->tag == T_FLOAT) return num_order(a, b);   \/\* as doubles; 3 unordered \*\/$//'

mutate "INT + FLOAT is integer arithmetic" numbers.c \
       's/^    return a->tag == T_FLOAT || b->tag == T_FLOAT;$/    return a->tag == T_FLOAT;/'

mutate "floor's INT round trip is not checked" numbers.c \
       's/^    if (v->tag == T_INT \&\& r != INTVAL(v)) type_err();$//'

mutate "floor and ceil take any double" numbers.c \
       's/^    if (!f_round_int(num_bits(v), up, \&r)) type_err();$/    (void)f_round_int(num_bits(v), up, \&r);/'

mutate "floor rounds up" numbers.c \
       's/^void prim_floor(void) { round_prim(0); }$/void prim_floor(void) { round_prim(1); }/'

mutate "typeOf a float is int" prims.c \
       's/^    case T_FLOAT:  push(str_float); break;$/    case T_FLOAT:  push(str_int); break;/'

mutate "toString refuses a float" strings.c \
       's/^    case T_FLOAT:  push(float_str(v)); return;     \/\* %f: "4.200000" (docs\/FLOAT.md) \*\/$//'

mutate "toString reads its float after the reserve" numbers.c \
       's/^    n = f_format(num_bits(v), buf);$/    n = (nursery_reserve(340), f_format(num_bits(v), buf));/'

mutate "the loader does not know K_FLOAT" main.c \
       's/^            case K_FLOAT:                       \/\* the same shape: kind is tag \*\/$//'

mutate "a FLOAT has no size" gc.c \
       's/case T_INT: case T_FLOAT: case T_THUNK:/case T_INT: case T_THUNK:/'

mutate "a null computed name is a type error" prims.c \
       's/^        if (nm->tag == T_NULL) continue;$//'

mutate "a clash of computed names is dropped in silence" prims.c \
       's/^        if (cnt == before) err_exit(E_DUPATTR);$//'

mutate "a computed name may carry context" prims.c \
       's/^        if (nm->tag != T_STRING || CTX(nm)) type_err();$/        if (nm->tag != T_STRING) type_err();/'

mutate "a computed key may carry context" prims.c \
       's/^    if (v->tag == T_STRING \&\& CTX(v)) type_err();$//'

mutate "mapAttrs passes the value where the name goes" prims.c \
       's/^        AVALUES(r, n)\[i\] = make_apply(make_apply(f, ANAMES(s, n)\[i\]), AVALUES(s, n)\[i\]);$/        AVALUES(r, n)[i] = make_apply(make_apply(f, AVALUES(s, n)[i]), ANAMES(s, n)[i]);/'

mutate "catAttrs takes a name with context" prims.c \
       's/^    if (nm->tag != T_STRING || CTX(nm)) type_err();$/    if (nm->tag != T_STRING) type_err();/'

mutate "groupBy takes a group with context" prims.c \
       's/^        if (CTX(g)) type_err();$//'

mutate "groupBy forces its list first" prims.c \
       '/^static void prim_groupby(void)/,/^}/ s/^    force_function_slot(2);$//'

mutate "zipAttrsWith does not force its function" prims.c \
       '/^static void prim_zipattrswith(void)/,/^}/ s/^    force_function_slot(2);$//'

mutate "genericClosure keeps a duplicate" prims.c \
       's/^        if (j < q) { vstack\[q\] = 0; continue; }$/        if (j < q) continue;/'

mutate "genericClosure: a NaN key is a key of its own" prims.c \
       's/^            if (c == 1 || c == 3) break;        \/\* the same key \*\/$/            if (c == 1) break;/'

mutate "genericClosure wants operator for an empty startSet" prims.c \
       's/^    if (AUX16(l) == 0) { rsp = b; push(lo); return; }   \/\* Nix returns it before reading operator \*\/$//'

mutate "isPath is isString" prims.c \
       's/^    case PRIM_ISPATH:          is_tag(T_PATH); break;$/    case PRIM_ISPATH:          is_tag(T_STRING); break;/'

mutate "sort's merge takes the right one on a tie" prims.c \
       's/^        vstack\[out++\] = !sort_less(fk, wr, wl) ? vstack\[wl++\] : vstack\[wr++\];$/        vstack[out++] = sort_less(fk, wl, wr) ? vstack[wl++] : vstack[wr++];/'

mutate "sort's insertion sort stops at 8" prims.c \
       's/^    if (end - begin <= 16) { sort_insertion(fk, begin, end); return; }$/    if (end - begin <= 8) { sort_insertion(fk, begin, end); return; }/'

mutate "sort does not reverse a decreasing run" prims.c \
       's/^        for (x = i, y = j; x + 1 < y; ++x, --y) sort_swap(fk, x, y - 1);   \/\* std::reverse(i, j) \*\/$/        for (x = i, y = j; 0; ++x, --y) sort_swap(fk, x, y - 1);/'

mutate "sort takes every middle run as increasing" prims.c \
       's/^    if (!sort_less(fk, middle, middle - 1)) {   \/\* \*(middle - 1) <= \*middle \*\/$/    if (1) {/'

mutate "sort compares elements it did not force" prims.c \
       's/^    for (i = 0; i < n; ++i) { push(RELEM(b, i, n)); force_top(); }$/    for (i = 0; i < n; ++i) push(RELEM(b, i, n));/'

# sort past the value stack (sort_long): its two lists written through the
# barrier, the data list too as the force loop fills it, and the ring turned
# over between forced elements.
mutate "sort's lists stored without the barrier" prims.c \
       's/^    list_put(fk + 1 + ((x \& 0x4000U) != 0), x \& 0x3FFFU, v);$/    { uint16_t r_ = fk + 1 + ((x \& 0x4000U) != 0); if (IS_RAM(rstack[r_])) ELEMS(rstack[r_])[x \& 0x3FFFU] = v; else card_write_at(PBITS(rstack[r_]) + (uint16_t)(4 + 4 * (x \& 0x3FFFU)), \&v, 4); }/'
mutate "sort's force loop stores without the barrier" prims.c \
       's/^        list_put(b + 2, i, pop());$/        { obj_t *v_ = pop(); if (IS_RAM(rstack[b + 2])) ELEMS(rstack[b + 2])[i] = v_; else card_write_at(PBITS(rstack[b + 2]) + (uint16_t)(4 + 4 * i), \&v_, 4); }/'
mutate "sort's force loop never turns the ring" prims.c \
       's/^        windows_maybe(); *\/\* no view held: each forced element.*$//'

mutate "sort forces the function of an empty list" prims.c \
       's/^    if (n == 0) { --vsp; push(lo); return; }$//'

mutate "a version's long run of digits is a number" strings.c \
       's/^        if (\*v > 214748364UL || (\*v == 214748364UL \&\& c\[i\] > '"'"'7'"'"')) return 0;$//'

mutate "pre is not before everything" strings.c \
       's/^    if (is_pre(a, na) \&\& !is_pre(b, nb)) return 1;$//'

mutate "2.3a sorts after 2.3.1" strings.c \
       's/^    if (n2) return 1;                           \/\* 2.3a < 2.3.1 \*\/$/    if (n2) return 0;/'

mutate "compareVersions forces its second argument first" strings.c \
       's/^    (void)nocx_slot(2);                         \/\* the first, then the second, as Nix \*\/$/    (void)nocx_slot(1);/'

mutate "parseDrvName splits at any dash" strings.c \
       's/^        if (STRBYTES(s)\[i\] == '"'"'-'"'"' \&\& i + 1 < n \&\& !IS_ALPHA(STRBYTES(s)\[i + 1\])) break;$/        if (STRBYTES(s)[i] == '"'"'-'"'"') break;/'

mutate "replaceStrings takes the last from that matches" strings.c \
       '/^static int replace_at/,/^}/ s/^    for (i = 0; i < n; ++i) {$/    for (i = n; i-- > 0; ) {/'

mutate "replaceStrings drops the used to's context" strings.c \
       's/^    x = ctx_join(vsp - used - 1, used + 1);$/    x = ctx_join(vsp - used - 1, 1);/'

mutate "a lambda with formals forgets its functionArgs chunk" prims.c \
       's/^    SET_HDR(o, T_LAMBDA, a + 1);$/    SET_HDR(o, T_LAMBDA, 0);/'

mutate "functionArgs takes any value" prims.c \
       's/^    if (v->tag != T_LAMBDA) type_err();$//'

mutate "functionArgs runs the chunk after its own" prims.c \
       's/^    CL_CODE(o) = chunk_info\[a - 1\].code;$/    CL_CODE(o) = chunk_info[a].code;/'

mutate "toJSON lets a function into the text" json.c \
       's/^        type_err();$/        break;/'

mutate "toJSON's tree takes outPath over __toString" json.c \
       '/^static void tree/,/^}/ s/^        if (find_attr(rstack\[k\], str_tostring, \&ix, \&x)) {$/        if (0) {/'

mutate "toJSON's text ignores outPath" json.c \
       '/^static void text/,/^}/ s/^        } else if (find_attr(o, str_outpath, \&ix, \&x)) {$/        } else if (0) {/'

mutate "toJSON leaves a backslash unescaped" json.c \
       's/^            if (c == '"'"'"'"'"' || c == '"'"'\\\\'"'"') {/            if (c == '"'"'"'"'"') {/'

mutate "toJSON passes a lone continuation byte" json.c \
       's/^        } else type_err();$/        } else { more = 0; lo = 0; hi = 0xFF; }/'

mutate "toJSON drops its context" json.c \
       's/^    STRCTX(r, t.len) = CTX(deref(rstack\[b + 1\]));$/    STRCTX(r, t.len) = 0;/'

mutate "fromJSON keeps a repeated key's first value" json.c \
       's/^    for (i = cnt; i-- > 0; ) insert_entry(set, cnt, \&got, vstack\[at + 2 \* i\], vstack\[at + 2 \* i + 1\]);$/    for (i = 0; i < cnt; ++i) insert_entry(set, cnt, \&got, vstack[at + 2 * i], vstack[at + 2 * i + 1]);/'

mutate "fromJSON takes an unsigned past INT64_MAX" json.c \
       's/^        if (v > 0x7FFFFFFFFFFFFFFFULL) type_err();   \/\* "outside of Nix integer range" \*\/$//'

mutate "fromJSON takes a lone low surrogate" json.c \
       's/^                if (cp >= 0xDC00 \&\& cp <= 0xDFFF) type_err();          \/\* a lone low surrogate \*\/$//'

mutate "fromJSON takes a NUL" json.c \
       's/^                if (cp == 0) type_err();        \/\* Nix strings hold no NUL \*\/$//'

mutate "fromJSON takes a raw control character" json.c \
       's/^        if (c < 0x20) type_err();               \/\* a control character must be escaped \*\/$//'

mutate "fromJSON ignores what follows the value" json.c \
       's/^    if (s.p != s.n) type_err();                 \/\* something after the value \*\/$//'

mutate "fromJSON takes an overflow as infinity" json.c \
       's/^    if (((bits >> 52) \& 0x7FF) == 0x7FF) type_err();   \/\* nlohmann: "number overflow" \*\/$//'

mutate "fromJSON wraps a wide negative integer" json.c \
       's/^    if (isint \&\& !over \&\& neg \&\& v <= ((uint64_t)1 << 63)) {   \/\* strtoll: it fits \*\/$/    if (isint \&\& !over \&\& neg) {/'

mutate "fromJSON does not skip a BOM" json.c \
       's/^        s.p = 3;$/        s.p = 0;/'

mutate "toXML looks into a repeated derivation" json.c \
       's/^            if (i < cnt) break;                 \/\* seen: "repeated" \*\/$//'

mutate "toXML's text never repeats a derivation" json.c \
       's/^            if (!fresh_drv(dp) || seen_before(seen, nseen, dp)) {$/            if (!fresh_drv(dp)) {/'

mutate "toXML leaves a newline unescaped" json.c \
       's/^        case '"'"'\\n'"'"': put(t, "\&#xA;", 5); break;$//'

mutate "toXML drops a lambda's ellipsis" json.c \
       's/^            if (info\[0\] \& 1) put(t, " ellipsis=\\"1\\"", 13);     \/\* the attributes sorted: ellipsis, name \*\/$//'

mutate "toXML does not log a formals lambda's set" json.c \
       's/^        if (lambda_kind(v, \&info) == 4 \&\& (a = AUX16(v)) != 0) {   \/\* formals: log its functionArgs set \*\/$/        if (lambda_kind(v, \&info) == 5 \&\& (a = AUX16(v)) != 0) {/'

mutate "toXML shows a primop as a function" json.c \
       's/^        case 3:                                 \/\* x: ... \*\/$/        case 1: case 2: case 3:/'

mutate "toXML forces a set's attributes before its type" json.c \
       '/^static void xtree/,/^}/ s/^        if (is_drv_forcing(rstack\[k\])) {$/        if (0 \&\& is_drv_forcing(rstack[k])) {/'

mutate "toPath takes a relative path" strings.c \
       's/^    if (n == 0 || STRBYTES(s)\[0\] != '"'"'\/'"'"') type_err();   \/\* "doesn.t represent an absolute path" \*\/$//'

mutate "toPath drops its context" strings.c \
       's/^    STRCTX(r, AUX16(p)) = CTX(deref(peek()));$/    STRCTX(r, AUX16(p)) = 0;/'

mutate "an alternative stops at its first arm's match (ECMAScript)" regex.c \
       's/^            p\[0\] = has ? F_ALTT : F_ALTF;$/            if (has) { p[0] = F_ALTT; break; } p[0] = F_ALTF;/'

mutate "a loop that matched still tries its exit (POSIX)" regex.c \
       '/^        case F_REP:$/,/^            break;$/ s/^            if (!has) { i = st->next; goto descend; }$/            { has = 0; i = st->next; goto descend; }/'

mutate "of two solutions as long, the last is kept" regex.c \
       's/^        if (has \&\& (sol == NONE || sol < cur)) {$/        if (has \&\& (sol == NONE || sol <= cur)) {/'

mutate "a loop is entered once at a place, not twice" regex.c \
       's/^        if (st->cnt < 2) {$/        if (st->cnt < 1) {/'

mutate "^ matches where each search starts" regex.c \
       's/^        if (cur == begin \&\& !(fl \& X_PREV)) { i = st->next; goto descend; }$/        if (cur == begin) { i = st->next; goto descend; }/'

mutate "a group's end is not undone with its arm" regex.c \
       's/^            RXB(cm + k) = p\[5\];$//'

mutate "split's retry after an empty match may be empty" regex.c \
       's/^            if (search(start, fl | X_NOT_NULL | X_CONT)) continue;$/            if (search(start, fl | X_CONT)) continue;/'

mutate "an interval's optional copies are left out" regex.c \
       's/^        for (i = 0; i != n; ++i) {$/        for (i = 0; i != 0; ++i) {/'

mutate "a backwards range is empty, not an error (unsigned chars)" regex.c \
       's/^    if (lo > hi) rx_fail(RX_EINVAL);$//'

mutate "any character may be escaped (not built strict)" regex.c \
       's/^        if (!is_spec(ch)) rx_fail(RX_EINVAL);$//'

mutate "a class name is not lowercased" regex.c \
       's/^        k = lookup(CLASS_NAMES, 1);$/        k = lookup(CLASS_NAMES, 0);/'

mutate "an equivalence class is the character alone" regex.c \
       's/^        if (ch >= '"'"'a'"'"' \&\& ch <= '"'"'z'"'"') setbit(bm, (uint8_t)(ch - 32));$//'

mutate "a ] first in a bracket closes it" regex.c \
       's/^        } else if (ch == '"'"']'"'"' \&\& !c->at_bstart) {\(.*\)$/        } else if (ch == '"'"']'"'"') {\1/'

mutate "a - after a range is a character (ECMAScript)" regex.c \
       's/^        if (\*lt != L_CHAR) rx_fail(RX_EINVAL); \(.*\)$/        if (*lt != L_CHAR) { push_char(bm, lt, last, '"'"'-'"'"'); return 1; }/'

mutate "the pattern is compiled once, before the string is forced" match.c \
       '/^    r = deref(vstack\[vsp - 2\]);$/{n;s/^    rx_compile(STRBYTES(r), AUX16(r));$//}'

mutate "the string is forced before the pattern is compiled" match.c \
       '/^    if (r->tag != T_STRING || CTX(r)) type_err();$/{n;s/^    rx_compile(STRBYTES(r), AUX16(r));$//}'

mutate "split's no match is a copy, without its context" match.c \
       's/^        nursery_reserve(8);$/        s = reserve(round4(AUX16(s)) + 16);/; s/^        ELEMS(l)\[0\] = vstack\[vsp - 1\];$/        ELEMS(l)[0] = piece(s, 0, AUX16(s));/'

mutate "the pieces keep the string's context" match.c \
       's/^    memcpy(STRBYTES(o), STRBYTES(s) + f, e - f);$/    memcpy(STRBYTES(o), STRBYTES(s) + f, e - f); STRCTX(o, e - f) = CTX(s);/'

mutate "a group that took no part is an empty string" match.c \
       's/^        else ELEMS(l)\[k - 1\] = obj_null;$/        else ELEMS(l)[k - 1] = piece(s, 0, 0);/'

mutate "a GS/OS builtin is refused before its arguments are forced" strings.c \
       's/^    for (k = arity; k; --k) force_slot(k);$//'

mutate "a GS/OS builtin is refused under the next one's name" strings.c \
       's/^    for (k = id - PRIM_FETCHGIT; k; --k) {$/    for (k = id - PRIM_FETCHGIT + 1; k; --k) {/'

mutate "findFile does not coerce an element's path before the name" strings.c \
       's/^        coerce_top(CO_PATH);$//'

mutate "findFile's name not found is GS/OS's, not a throw" strings.c \
       's/^    err_exit(E_THROW);$/    err_exit(E_GSOS);/'

mutate "findFile's prefix fits a name without its /" strings.c \
       's/^        if (pl \&\& pl < nl \&\& STRBYTES(nm)\[pl\] != '"'"'\/'"'"') continue;$//'

mutate "findFile's prefix may have context" strings.c \
       '/^            p = force_pop_as(T_STRING, \&v);$/{n;s/^            if (CTX(p)) type_err();$//}'

mutate "scopedImport's scope need not be a set" strings.c \
       's/^        if (deref(vstack\[vsp - 2\])->tag != T_ATTRS) type_err();$//'

mutate "import is refused before its path is forced" strings.c \
       '/^_Noreturn void prim_import(uint16_t scoped)$/,/^}$/ s/^    force_slot(1);$//'

mutate "an inline table may be extended" toml.c \
       's/^            if (fmt == F_ONELINE) tm_fail(TM_EINVAL);           \/\* an inline table is immutable \*\/$//'

mutate "a dotted key may reopen a header's table" toml.c \
       's/^            if (kind == K_DOTTED \&\& fmt != F_DOTTED) tm_fail(TM_EINVAL);$//'

mutate "a header may define a table again" toml.c \
       's/^        if (TMB(f) != TM_TABLE || N_FMT(f) != F_IMPLICIT) tm_fail(TM_EINVAL);$/        if (TMB(f) != TM_TABLE) tm_fail(TM_EINVAL);/'

mutate "an implicit table may not be defined by a header" toml.c \
       's/^        if (TMB(f) != TM_TABLE || N_FMT(f) != F_IMPLICIT) tm_fail(TM_EINVAL);$/        tm_fail(TM_EINVAL);/'

mutate "[[a]] appends to an inline array of tables" toml.c \
       's/^        if (!is_aot(f) || N_FMT(f) != F_AOT) tm_fail(TM_EINVAL);$/        if (!is_aot(f)) tm_fail(TM_EINVAL);/'

mutate "[a.b] under [[a]] goes into its first table" toml.c \
       's/^            t = I_VAL(N_LAST(f));$/            t = I_VAL(N_FIRST(f));/'

mutate "an inline table may end with a comma (TOML 1.1)" toml.c \
       's/^            if (comma) tm_fail(TM_EINVAL);$//'

mutate "two pairs may share a line" toml.c \
       's/^        if (!nlf) tm_fail(TM_EINVAL);$//'

mutate "a decimal past int64 wraps" toml.c \
       's/^                    : v > 922337203685477580LL || (v == 922337203685477580LL \&\& x > 7)) tm_fail(TM_EINVAL);$/                    : 0) tm_fail(TM_EINVAL);/'

mutate "a float past the largest double is infinity" toml.c \
       's/^        if ((b \& 0x7FFFFFFFFFFFFFFFULL) == 0x7FF0000000000000ULL) tm_fail(TM_EINVAL);  \/\* overflow: failbit \*\/$//'

mutate "a multi-line string keeps its first newline" toml.c \
       's/^        if (IN(from) == '"'"'\\n'"'"') ++from;$/        if (0) ++from;/'

mutate "a line-ending backslash keeps what follows" toml.c \
       's/^            if (ml \&\& (q = s_escaped_newline(from, end)) != NONE) from = q;$/            if (0) from = q;/'

mutate "the quotes beside the closing ones are not the string's" toml.c \
       '/^    q = s_quotes(p, qc);$/{n;s/^    if (q != NONE) p = q;$//}'

mutate "a set's names in order of length first" toml.c \
       's/^    return c < 0 || (c == 0 \&\& la < lb);$/    return la < lb || (la == lb \&\& c < 0);/'

mutate "a BOM is part of the first key" toml.c \
       's/^    if (n >= 3 \&\& IN(0) == 0xEF \&\& IN(1) == 0xBB \&\& IN(2) == 0xBF) p = 3;$//'

mutate "fromTOML lets a NUL through" json.c \
       's/^    for (i = 0; i != n; ++i) if (!b\[i\]) err_exit(E_TOML);$/    for (i = 0; i != n; ++i) if (0 \&\& !b[i]) err_exit(E_TOML);/'

mutate "a path segment may be an integer (toString's rules)" strings.c \
       '/^void prim_pathinterp(void)$/,/^}$/ s/^        coerce_top(CO_PATH);$/        coerce_top(CO_STRING);/'

mutate "a path segment may carry context" strings.c \
       '/^void prim_pathinterp(void)$/,/^}$/ s/^        if (CTX(s)) type_err();$//'

mutate "// drops the left side's positions" prims.c \
       's/^            APOS(o, n)\[k\] = APOS(a, na)\[ia\];    \/\* an attribute keeps its position \*\/$//'

mutate "a copied entry (removeAttrs, intersectAttrs) loses its position" prims.c \
       's/^    APOS(dst, n)\[i\] = APOS(src, ns)\[j\];$//'

mutate "mapAttrs keeps the positions" prims.c \
       's/^        APOS(r, n)\[i\] = 0;                      \/\* Nix.s mapAttrs: no positions \*\/$//'

mutate "listToAttrs takes no position from the value" prims.c \
       's/^        SCRATCH_W(i) = APOS(set, AUX16(set))\[ix\];$/        SCRATCH_W(i) = 0;/'

mutate "listToAttrs's insertions never turn the window ring over" prims.c \
       's/^        windows_maybe();                        \/\* each insertion views promoted names, and the$/        \/\* each insertion views promoted names, and the/'

mutate "sha512 pads as if its length were 8 bytes, as md5's" hashes.c \
       's/    if (left >= bs - (algo == HS_SHA512 ? 16 : 8)) {/    if (left >= bs - 8) {/'

mutate "the length in bits loses its third byte" hashes.c \
       's/buf\[57\] = BYTE_OF(bits, 1); buf\[58\] = BYTE_OF(bits, 2);/buf[57] = BYTE_OF(bits, 1);/'

mutate "a promoted string is read from its header, not its bytes" hashes.c \
       's/    if (IS_MATURE(so)) card_read_at(PBITS(so) + 4 + off, dst, n);/    if (IS_MATURE(so)) card_read_at(PBITS(so) + off, dst, n);/'

mutate "the last partial block's bytes are not read" hashes.c \
       's/^    msg_bytes(so, off, buf, left);$/    memset(buf, 0, left);/'

mutate "md5 reads the message words in order in every round" hashes.c \
       's/        t = a + f + K\[i\] + X\[G\[i\]\];/        t = a + f + K[i] + X[G[i \& 15]];/'

mutate "sha1's digest is its words little-endian" hashes.c \
       's/for (i = 0; i < 20; ++i) dig\[i\] = ((uint8_t \*)st)\[(i \& ~3U) + 3 - (i \& 3)\];/for (i = 0; i < 20; ++i) dig[i] = ((uint8_t *)st)[i];/'

mutate "sha512 starts from its round constants, not its H0" hashes.c \
       's/    if (algo == HS_SHA512) memcpy(st, SHA512_H, 64);/    if (algo == HS_SHA512) memcpy(st, SHA512_K, 64);/'

mutate "sha1's schedule rotates by 0" hashes.c \
       's/            W\[i \& 15\] = ROTL32(t, 1);/            W[i \& 15] = t;/'

mutate "sha512 is answered as sha256" strings.c \
       's/    if (is_lit(t, "sha512", 6)) return HS_SHA512;/    if (is_lit(t, "sha512", 6)) return 0;/'

mutate "a link is never followed" gsos.c \
       's/^        if (res_kind(\&err) != K_LINK) continue;$/        if (res_kind(\&err) != 0xFF) continue;/'

mutate "a relative link target starts from the root" gsos.c \
       's/^        else res_pop();$/        else *(uint16_t *)G_RES = 0;/'

mutate "Ancestors and none resolve the last component too" gsos.c \
       's/^        if (mode != R_FULL) {                   \/\* the last component stays as it is \*\/$/        if (0) {/'

mutate "no resolution lets an ancestor link through" gsos.c \
       's/^        if (mode == R_NONE) err_exit(E_FILE);   \/\* "path .\.\.\.. is a symlink" \*\/$//'

mutate "pathExists ignores a trailing slash" gsos.c \
       's/^    \*dir = n \&\& (STRBYTES(s)\[n - 1\] == .\/. ||/    *dir = 0 \&\& (STRBYTES(s)[n - 1] == '"'"'\/'"'"' ||/'

mutate "the link limit is never reached" gsos.c \
       's/^        if (links-- == 0) err_exit(E_FILE);     \/\* "infinite symlink recursion" \*\/$/        if (links-- == 0 \&\& 0) err_exit(E_FILE);/'

mutate "readFile takes a NUL" gsos.c \
       's/^    if (text) for (i = 0; i < n; ++i) if (b\[i\] == 0) err_exit(E_FILE);$/    if (0) for (i = 0; i < n; ++i) if (b[i] == 0) err_exit(E_FILE);/'

mutate "hashFile refuses a NUL as readFile does" gsos.c \
       's/^    push_file(0);$/    push_file(1);/'

mutate "readFile reads a directory" gsos.c \
       's/^    if (res_kind(\&err) != K_FILE) err_exit(E_FILE);   \/\* not there, or a directory: GS\/OS opens those \*\/$/    (void)err;/'

mutate "getEnv never finds a variable" gsos.c \
       's/^    len = gs_call(0x010B, \&rv) ? 0 : \*(uint16_t \*)(G_TMP + 2);   \/\* no shell: "" \*\/$/    len = gs_call(0x010B, \&rv) ? 0 : 0;/'

mutate "a symlink is a regular file" gsos.c \
       's/^    if (ftype == FT_LINK \&\& aux == AUX_LINK) return K_LINK;$//'

mutate "a ':' in a name is passed to GS/OS" gsos.c \
       's/^            if (G_REST\[c + i\] == .:.) gsos_exit(":", 1);      \/\* no FST has a .:. in a name \*\/$//'

mutate "the root is passed to GS/OS" gsos.c \
       's/^    if (\*(uint16_t \*)G_RES == 0) gsos_exit("\/", 1);   \/\* the root has no GS\/OS name \*\/$//'

mutate "a string with a context is read as a path" gsos.c \
       's/^    if (s->tag == T_STRING \&\& CTX(s)) gsos_exit("realise", 7);$//'

mutate "a relative string is taken as a path" gsos.c \
       's/^    if (n == 0 || STRBYTES(s)\[0\] != .\/.) type_err();   \/\* "doesn.t represent an absolute path" \*\/$/    if (n == 0) type_err();/'

mutate "an insertion leaves the positions behind" prims.c \
       's/^        APOS(set, cap)\[k\] = APOS(set, cap)\[k - 1\];$//'

mutate "a literal's positions start one late" prims.c \
       's/^        if (p) APOS(o, n)\[i\] = p + i;$/        if (p) APOS(o, n)[i] = p + i + 1;/'

mutate "a fresh set's positions are not cleared" data.c \
       's/^    if (n) memset(APOS(o, n), 0, pad);            \/\* no positions \*\/$//'

mutate "the collector forgets the position column" gc.c \
       's/^    case T_ATTRS:  return n ? 4 + 12 \* n + round4(n + n) : 8;   \/\* the positions after the names \*\/$/    case T_ATTRS:  return n ? 4 + 12 * n : 8;/'

mutate "unsafeGetAttrPos forces the set before the name" prims.c \
       '/^static void prim_unsafegetattrpos(void)$/,/^}$/ s/^    force_slot(2);                              \/\* the name first, as Nix \*\/$/    force_slot(1); force_slot(2);/'

# The regions (memory.c, plan 2): every bank is the Memory Manager's grant,
# and each tag is its own region's. a2min grants the nursery bank 2, so a tag
# left at bank 1 writes where the VM asked for nothing.
mutate "regions: the nursery's tag is bank 1's" memory.c \
       's/^    young_hi  = (uint16_t)(0x8000U | BYTE_OF(nursery_base, 2));$/    young_hi  = 0x8001U;/'
mutate "regions: the windows laid down in the stage" memory.c \
       's/^    window_hi = (uint16_t)(0x8000U | BYTE_OF(window_base, 2));$/    window_hi = (uint16_t)(0x8000U | BYTE_OF(stage_base, 2));/'
mutate "regions: the collector stages into the nursery" memory.c \
       's/^    stage_hi  = (uint16_t)(0x8000U | BYTE_OF(stage_base, 2));$/    stage_hi  = young_hi;/'
mutate "regions: the remembered set over the window ring" memory.c \
       's/^    rset_at   = (void \*)(YOUNG_TAG | RSET_BASE);$/    rset_at   = (void *)(YOUNG_TAG | window_base);/'

# The C stack (memory.c stack_init, main.c vm_entry; plan 2): a bank-0 block
# the VM asks for, the largest up to 20 KB, S moved to its top.
# eval-okay-deep-nesting goes 19 KB deep.
mutate "stack: its top one past the block" memory.c \
       's/^    return (uint16_t)(stack_floor + n - 1);$/    return (uint16_t)(stack_floor + n);/'
mutate "stack: the search keeps its first fit" memory.c \
       's/^        else { DisposeHandle(h); lo = mid; }$/        else { DisposeHandle(h); lo = mid; break; }/'
mutate "stack: S never moved to the block" main.c \
       '/^    asm {$/,/^    }$/ s/^        tcs$/        nop/'

# The card's slot (card.c card_find; plan 2, Task 5): only a slot set to Your
# Card in $C02D is read; a2min ends a VM run that reads any other.
mutate "slots: the scan ignores \$C02D" card.c \
       's/^        if ((yours \& bit) \&\& cr8(REG_CTRL) == CARD_ID \&\& card_echoes()) {$/        if (cr8(REG_CTRL) == CARD_ID \&\& card_echoes()) {/'
# An ID of $A2 is not the card (card_echoes): every run here has slot 7 set to
# Your Card and empty, its floating bus reading $A2 (A2MIN_FLOAT_SLOT, above).
mutate "slots: an ID of \$A2 taken for the card" card.c \
       's/^        if ((yours \& bit) \&\& cr8(REG_CTRL) == CARD_ID \&\& card_echoes()) {$/        if ((yours \& bit) \&\& cr8(REG_CTRL) == CARD_ID) {/'
mutate "slots: each slot tested against its neighbour's bit" card.c \
       's/^    for (slot_x = 0x70, bit = 0x80; /    for (slot_x = 0x70, bit = 0x40; /'

# The signature check (ed25519.c, ED25519.md): each of libsodium's rules, and
# what the arithmetic must get right -- held to SIG_LINES (above).
mutate_sig "ed25519: S's canonicity test removed" ed25519.c \
       '/^    if (!s_canonical(sig + 32)) return ED_S_NONCANONICAL;$/d'
mutate_sig "ed25519: the R list skipped" ed25519.c \
       '/^    if (small_order(sig)) return ED_R_SMALL;$/d'
mutate_sig "ed25519: A's canonicity test removed" ed25519.c \
       '/^    if (!a_canonical(A)) return ED_A_NONCANONICAL;$/d'
mutate_sig "ed25519: the A list skipped" ed25519.c \
       '/^    if (small_order(A)) return ED_A_SMALL;$/d'
mutate_sig "ed25519: a non-square accepted as A" ed25519.c \
       '/^        if (!fe_iszero(chk)) return 0;$/d'
mutate_sig "ed25519: A, not -A, decoded" ed25519.c \
       's/^    if (fe_isneg(h->X) == (s\[31\] >> 7)) {$/    if (fe_isneg(h->X) != (s[31] >> 7)) {/'
# A's sign bit read as 0: every A with the bit clear still decodes right, so
# only a valid line whose key has it set catches this -- host.vec has two
# keys, made with opposite sign bits, and SIG_LINES one valid line of each.
mutate_sig "ed25519: A's sign bit ignored in the decode" ed25519.c \
       's/^    if (fe_isneg(h->X) == (s\[31\] >> 7)) {$/    if (fe_isneg(h->X) == 0) {/'
# The sign bit: left out of R', a valid signature whose R has it set is
# refused (b04-ok-176 and key2-b00-ok-111 in the vectors of 2026-12-06; the
# keys are new each run, and about half of all R's have it). Masked out of
# the compare instead -- y alone compared, so -R' would pass -- it SURVIVES
# every line of tests/sig (measured, all 143 before the key2-* lines, which
# are valid or change k): flipping R's top bit changes k as well, so no
# line's R differs from its R' in that bit alone. Such a line needs S solved
# for the flipped R with the secret key, and the vectors' generators have no
# secret and no curve.
mutate_sig "ed25519: the sign bit left out of R'" ed25519.c \
       '/^    w->e\[31\] |= (uint8_t)(fe_isneg(w->t.X) << 7);$/d'
mutate_sig "ed25519: SHA-512's last block dropped" hashes.c \
       '/^    s->buf\[123\] = /{n;/^    sha512_block(s->h, s->buf);$/d}'
mutate_sig "ed25519: SHA-512's block of padding dropped" hashes.c \
       's/^    if (fill > 112) {$/    if (0) {/'
mutate_sig "ed25519: the reduction mod L skipped" ed25519.c \
       's/^            if (sc_ge_l(r))$/            if (0)/'

# The printer (print.c, COMPILER.md "Stage 4"): A2MIN_PRINT=1 holds what the VM
# prints to what a2min prints, in every mode; eval-okay-print-rules shows each
# rule in its answer.
mutate "the printer does not escape \${" print.c \
       "s|case '\$':|case 1:|"
mutate "the printer never says «repeated»" print.c \
       's|if (seen(p)) {|if (0 \&\& seen(p)) {|'
mutate "the printer leaves the keyword if unquoted" print.c \
       's|#define KEYWORDS "\\002if|#define KEYWORDS "\\002IF|'
mutate "the printer drops a set's last ;" print.c \
       's|if (f->tag == T_ATTRS \&\& f->i) put(";", 1);|if (f->tag == T_ATTRS \&\& f->i \&\& f->i < f->n) put(";", 1);|'
mutate "the printer prints an INDIRECT as itself" print.c \
       's|if (tag != T_INDIRECT) break;|break;|'
mutate "the printer prints a float as toJSON does" print.c \
       's|put(buf, f_g(bits, buf));|put(buf, f_json(bits, buf));|'
mutate "the printer drops a negative number's sign" print.c \
       "s|    if (v < 0) buf\[n++\] = '-';|    if (0) buf[n++] = '-';|"
mutate "the printer reads a mature object in place" print.c \
       's|if (IS_MATURE(p)) card_read_at|if (0) card_read_at|'
mutate "the printer leaves out a throw's message" print.c \
       's#if (code == E_THROW || code == E_ABORT || code == E_GSOS) {#if (0) {#'
mutate "the printer cuts a string at its first block" print.c \
       's|for (at = 0; at < len; at = (uint16_t)(at + n)) {|for (at = 0; at < len \&\& at < 64; at = (uint16_t)(at + n)) {|'

echo
echo "$pass mutations caught, $fail not caught"
[ "$fail" -eq 0 ] || exit 1
echo "MUTATION PASS: every broken collector, derivation, float, attribute-name, primop, JSON, XML, TOML, regex, position, hash, GS/OS, file and printer rule is caught by the fixtures, and every broken signature rule above by the Ed25519 vectors"
