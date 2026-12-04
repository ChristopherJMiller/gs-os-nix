# 630 records sorted past the old ceiling (506 at the top level), in the lists
# (HEAP.md "Long lists", step 1), with the youngest of them moved into old
# slots: what the barrier in sort's own stores (sort_lset) is for.
#
# The first record's forcing allocates ~130 KB of strings (16 of 4 KB, each
# built by doubling: a mature object is viewed whole, so none is near
# WINDOW_MAX), so a collection
# promotes the data list and the input's thunks. Each later record is two
# stores of a young value into a mature object (its thunk's update and its
# slot), so a full remembered set (256) collects every 128 records, and the
# last 117 (629 = 2 x 256 + 117, whether a record is one store or two) are
# young when the force loop ends, in a nursery with room for the rest. Their
# keys are the smallest, so the merge stores them into slots 13-129, which
# were written before those collections and are not remembered. The strings
# after the sort collect while the answer is live, before any of it is read:
# a slot the barrier missed would point into the reused nursery.
let
  d = s: s + s;
  big = j: builtins.stringLength (d (d (d (d (d (d (d (d (d (d (d (d (toString j)))))))))))));
  strings = from: builtins.foldl' (a: j: a + big j) 0 (builtins.genList (j: from + j) 16);
  heavy = strings 0;
  mk = i: if i == 0 then builtins.seq heavy { k = 0; } else { k = if i < 500 then i else i - 700; };
  xs = builtins.sort (a: b: a.k < b.k) (builtins.genList mk 630);
  churn = strings 16;
in builtins.seq (builtins.length xs) (builtins.seq churn
  [ (builtins.elemAt xs 0).k (builtins.elemAt xs 129).k (builtins.elemAt xs 130).k (builtins.elemAt xs 629).k
    (builtins.foldl' (a: r: a + r.k) 0 xs) ])
