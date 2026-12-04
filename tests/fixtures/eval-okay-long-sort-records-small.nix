# 520 records sorted by a key that is 1 for the first half and 0 for the
# second, past the old ceiling (506 at the top level), in the lists (HEAP.md
# "Long lists", step 1): stable, so each half keeps its order through the
# merge. Each record is made as the sort forces it, younger than the data
# list a collection may have promoted, so it goes in through the barrier
# (caught at GC period 3 without it). Under mature stress 520 records take
# about 5 minutes (325 s, 2026-12-03).
let
  k = builtins.sort (a: b: a.k < b.k) (builtins.genList (i: { k = 1 - i / 260; inherit i; }) 520);
in [ (builtins.elemAt k 0).i (builtins.elemAt k 259).i (builtins.elemAt k 260).i (builtins.elemAt k 519).i ]
