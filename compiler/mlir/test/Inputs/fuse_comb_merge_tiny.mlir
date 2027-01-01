// %x and %y come from two groups, and the muxes reading them wake on both
// and on a register each, so merge-tiny-ops runs the two muxes as one comb.
// A two-op group with the same sources and a group reading another
// producer stay apart.
func.func @MergeTiny(%clk : !pyc.clock, %rst : !pyc.reset, %a : i2, %b : i1,
                    %c : i1, %d : i1, %e : i1, %f : i1) -> (i1, i1, i1, i1) {
  %c0 = pyc.constant 0 : i2
  %z = pyc.constant 0 : i1
  %p = pyc.reg %clk, %rst, %a, %c0 : i2
  %q = pyc.reg %clk, %rst, %b, %z : i1
  %r = pyc.reg %clk, %rst, %c, %z : i1
  %s = pyc.reg %clk, %rst, %d, %z : i1
  %u = pyc.reg %clk, %rst, %e, %z : i1
  %t = pyc.reg %clk, %rst, %f, %z : i1
  %x = pyc.extract %p {lsb = 0 : i64, msb = 0 : i64} : i2 -> i1
  %y = pyc.not %q : i1
  %w = pyc.not %u : i1
  %g = pyc.or %w, %r : i1, i1 -> i1
  %a1 = pyc.mux %x, %y, %r : i1, i1, i1 -> i1
  %b1 = pyc.mux %y, %x, %s : i1, i1, i1 -> i1
  %c1 = pyc.and %x, %y : i1, i1 -> i1
  %c2 = pyc.xor %c1, %t : i1, i1 -> i1
  %d1 = pyc.xor %x, %w : i1, i1 -> i1
  return %a1, %b1, %c2, %d1 : i1, i1, i1, i1
}
