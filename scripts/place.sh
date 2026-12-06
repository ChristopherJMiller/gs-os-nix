#!/usr/bin/env bash
# Place and route one RTL top on the card's FPGA, and print what it costs.
#
# `just area` counts LUT4 after synthesis with -noabc9, fast and stable; the
# count that matters is the placed one (HARDWARE.md HW-8), and so is the clock
# the routed design meets. This is HW-8's measurement, repeatable: yosys's
# default synth_ecp5 flow, then nextpnr on the LFE5U-25F-6BG256C, out of
# context (no I/O), seed 1, constrained to 40 MHz.
#
#   placed LUT4 <n> of 24288 (<p>%), FF <m>, Fmax <f> MHz
#   placed MULT18X18D <d>, DP16KD <b>
#
# LUT4 is nextpnr's TRELLIS_COMB (one LUT4 each); Fmax is the routed figure for
# the clock `clk`. Exit 1 if synthesis or routing fails, or the log lacks a
# number. Usage: place.sh [top]   (default a2nix_card)
set -euo pipefail

RTL="rtl/sha256_core.v rtl/sha256.v rtl/storepath.v rtl/keycam.v rtl/alu64.v rtl/mmengine.v rtl/a2nix_card.v"
TOP=${1:-a2nix_card}

WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

yosys -q -l "$WORK/yosys.log" -p "read_verilog -Irtl $RTL; synth_ecp5 -top $TOP -json $WORK/$TOP.json" \
    > /dev/null 2>&1 || { tail -30 "$WORK/yosys.log"; echo "place: synthesis of $TOP failed" >&2; exit 1; }

nextpnr-ecp5 --25k --package CABGA256 --speed 6 --out-of-context --seed 1 --freq 40 \
    --json "$WORK/$TOP.json" --log "$WORK/nextpnr.log" > /dev/null 2>&1 \
    || { tail -30 "$WORK/nextpnr.log"; echo "place: nextpnr failed for $TOP" >&2; exit 1; }

log="$WORK/nextpnr.log"
# "Info: \t          TRELLIS_COMB: 14680/ 24288    60%"
use() { grep -E "^Info:[[:space:]]+$1:" "$log" | tail -1 | sed -E 's/.*: *([0-9]+) *\/ *([0-9]+) +([0-9]+)%.*/\1 \2 \3/'; }
read -r lut lut_of lut_pct <<< "$(use TRELLIS_COMB)"
read -r ff _ _ <<< "$(use TRELLIS_FF)"
read -r dsp _ _ <<< "$(use MULT18X18D)"
read -r bram _ _ <<< "$(use DP16KD)"
# The routed figure is the last "Max frequency for clock" line.
fmax=$(grep -E "Max frequency for clock '[^']*clk[^']*'" "$log" | tail -1 \
    | sed -E 's/.*: *([0-9.]+) MHz.*/\1/')

if [ -z "${lut:-}" ] || [ -z "${ff:-}" ] || [ -z "${fmax:-}" ]; then
    tail -40 "$log"
    echo "place: no utilisation or Fmax in nextpnr's log for $TOP" >&2
    exit 1
fi
echo "placed LUT4 $lut of $lut_of ($lut_pct%), FF $ff, Fmax $fmax MHz"
echo "placed MULT18X18D ${dsp:-0}, DP16KD ${bram:-0}"
