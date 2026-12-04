# sort past its old ceiling (2n + 8 value-stack slots: 506 elements at the top
# level) to 15,000, in two lists, the data and peeksort's buffer (HEAP.md
# "Long lists", step 1), with the comparisons peeksort makes unchanged.
# 15,000 in two ascending runs: peeksort finds them and merges through the
# whole buffer (a pseudo-random 15,000 makes ~190,000 comparisons, ~3G
# cycles, past a2min's budget; eval-okay-long-sort-random-small sorts one at
# 520). A throw from the comparator, caught, once both lists are made; then a
# comparator that is no order over the same 15,000, forced and mature by
# then, so the force loop must turn the window ring over. 600 records sorted
# stably by a repeated key. A sort of 300 on a deep stack -- inside a filter
# that stages 700 (prims.c STAGE_FITS) -- where 2n + 8 slots do not fit,
# takes the lists too.
let
  q = builtins.genList (x: x) 7500 ++ builtins.genList (x: x) 7500;
  s = builtins.sort builtins.lessThan q;
  t = builtins.tryEval (builtins.sort (a: b: throw "x") q);
  w = builtins.sort (a: b: true) q;
  k = builtins.sort (a: b: a.k < b.k) (builtins.genList (i: { k = i - i / 10 * 10; inherit i; }) 600);
  r = builtins.genList (i: (i * 7919 + 13) - (i * 7919 + 13) / 2003 * 2003) 300;
  d = builtins.filter (x: if x == 650 then builtins.elemAt (builtins.sort builtins.lessThan r) 299 == 2001 else true)
        (builtins.genList (x: x) 700);
in [
  (builtins.length s) (builtins.elemAt s 0) (builtins.elemAt s 1) (builtins.elemAt s 7777) (builtins.elemAt s 14999)
  t.success (builtins.length w) (builtins.elemAt w 0) (builtins.elemAt w 7500) (builtins.elemAt w 14999)
  (builtins.elemAt k 0).i (builtins.elemAt k 1).i (builtins.elemAt k 599).i
  (builtins.length d)
]
