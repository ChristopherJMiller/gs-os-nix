# eval-okay-long-sort's two runs at 520, past the old ceiling (506 at the top
# level), in the lists (HEAP.md "Long lists", step 1): the size every stress
# mode can afford, mature stress among them. The merge through the buffer, a
# throw from the comparator once both lists are made, and a comparator that
# is no order.
let
  q = builtins.genList (x: x) 260 ++ builtins.genList (x: x) 260;
  s = builtins.sort builtins.lessThan q;
  t = builtins.tryEval (builtins.sort (a: b: throw "x") q);
  w = builtins.sort (a: b: true) q;
in [
  (builtins.length s) (builtins.elemAt s 0) (builtins.elemAt s 1) (builtins.elemAt s 277) (builtins.elemAt s 519)
  t.success (builtins.length w) (builtins.elemAt w 0) (builtins.elemAt w 260) (builtins.elemAt w 519)
]
