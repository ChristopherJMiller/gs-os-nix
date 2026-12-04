# sort of a pseudo-random 520, past the old ceiling (506 at the top level),
# in the lists (HEAP.md "Long lists", step 1): every branch of peeksort --
# insertion sorts, runs reversed, merges at every level -- reads and writes
# them. A throw from the comparator part-way, caught, leaves them half
# merged. Under mature stress (all live data copied at every boundary) it
# takes about 5 minutes (321 s, 2026-12-03).
let
  r = builtins.genList (i: (i * 7919 + 13) - (i * 7919 + 13) / 2003 * 2003) 520;
  s = builtins.sort builtins.lessThan r;
  t = builtins.tryEval (builtins.sort (a: b: if a == 442 then throw "x" else a < b) r);
in [ (builtins.length s) (builtins.head s) (builtins.elemAt s 260) (builtins.elemAt s 519) t.success ]
