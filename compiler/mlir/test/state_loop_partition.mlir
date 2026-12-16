// State-loop partition: regs on the same clock share a loop id; a second clock
// gets its own loop; a clk alias resolves into the same loop. Run with:
//   pyc-opt state_loop_partition.mlir \
//     --pass-pipeline='builtin.module(func.func(pyc-state-loop-partition))'
//
// Before the ids are assigned a signal enable is folded into the register's
// data input, and a delay line with a signal enable is expanded into its
// register chain. The TWICE checks cover a pipeline that runs the pass twice.

// CHECK-LABEL: func.func @two_domains
// CHECK-SAME: pyc.stats.loop_groups = 2 : i64
// CHECK-SAME: pyc.stats.loop_lanes = 4 : i64
func.func @two_domains(%clk: !pyc.clock, %clk2: !pyc.clock, %rst: !pyc.reset, %in: i8) -> i8 {
  %c0 = arith.constant 0 : i8
  %en = arith.constant 1 : i1
  %clk_alias = pyc.alias %clk : !pyc.clock
  // Same domain: loop 0.
  // CHECK: pyc.reg %{{.*}}, %{{.*}}, %{{.*}}, %{{.*}}, %{{.*}} {pyc.loop_id = 0 : i64}
  %q0 = pyc.reg %clk, %rst, %en, %in, %c0 : i8
  // CHECK: pyc.reg %{{.*}}, %{{.*}}, %{{.*}}, %{{.*}}, %{{.*}} {pyc.loop_id = 0 : i64}
  %q1 = pyc.reg %clk, %rst, %en, %q0, %c0 : i8
  // Alias resolves to the same loop.
  // CHECK: pyc.reg %{{.*}}, %{{.*}}, %{{.*}}, %{{.*}}, %{{.*}} {pyc.loop_id = 0 : i64}
  %q2 = pyc.reg %clk_alias, %rst, %en, %q1, %c0 : i8
  // Second clock: loop 1.
  // CHECK: pyc.reg %{{.*}}, %{{.*}}, %{{.*}}, %{{.*}}, %{{.*}} {pyc.loop_id = 1 : i64}
  %q3 = pyc.reg %clk2, %rst, %en, %q2, %c0 : i8
  return %q3 : i8
}

// CHECK-LABEL: func.func @no_regs
// CHECK-SAME: pyc.stats.loop_groups = 0 : i64
// CHECK-SAME: pyc.stats.loop_lanes = 0 : i64
func.func @no_regs(%a: i8) -> i8 {
  // CHECK-NOT: pyc.loop_id
  // CHECK: arith.addi %{{.*}}, %{{.*}} : i8
  %r = arith.addi %a, %a : i8
  return %r : i8
}

// CHECK-LABEL: func.func @fold_enable
// CHECK-SAME: pyc.state_hold_folded
// CHECK-SAME: pyc.stats.delay_line_expanded = 0 : i64
// CHECK-SAME: pyc.stats.loop_lanes = 2 : i64
// CHECK-SAME: pyc.stats.reg_enable_folded = 2 : i64
// TWICE-LABEL: func.func @fold_enable
// TWICE: pyc.wire : i8
// TWICE: pyc.mux
// TWICE: pyc.wire : i8
// TWICE: pyc.mux
// TWICE-NOT: pyc.mux
// TWICE-NOT: pyc.wire : i8
func.func @fold_enable(%clk: !pyc.clock, %rst: !pyc.reset, %en: i1, %en2: i1, %in: i8) -> i8 {
  %c0 = arith.constant 0 : i8
  // CHECK: %[[h0:.*]] = pyc.wire : i8
  // CHECK: %[[q0:.*]] = pyc.reg %{{[^,]+}}, %{{[^,]+}}, %{{[^,]+}}, %[[h0]], %{{[^,]+}} {pyc.loop_id = 0 : i64} : i8
  // CHECK: %[[m0:.*]] = pyc.mux %{{[^,]+}}, %{{[^,]+}}, %[[q0]] : i1, i8, i8 -> i8
  // CHECK: pyc.assign %[[h0]], %[[m0]] : i8
  // CHECK: %[[h1:.*]] = pyc.wire : i8
  // CHECK: %[[q1:.*]] = pyc.reg %{{[^,]+}}, %{{[^,]+}}, %{{[^,]+}}, %[[h1]], %{{[^,]+}} {pyc.loop_id = 0 : i64} : i8
  // CHECK: %[[m1:.*]] = pyc.mux %{{[^,]+}}, %[[q0]], %[[q1]] : i1, i8, i8 -> i8
  // CHECK: pyc.assign %[[h1]], %[[m1]] : i8
  // CHECK: return %[[q1]] : i8
  %q0 = pyc.reg %clk, %rst, %en, %in, %c0 : i8
  %q1 = pyc.reg %clk, %rst, %en2, %q0, %c0 : i8
  return %q1 : i8
}

// A constant enable is left alone, also when read through a single-driver wire.
// CHECK-LABEL: func.func @const_enable
// TWICE-LABEL: func.func @const_enable
// TWICE-NOT: pyc.mux
// CHECK-SAME: pyc.stats.reg_enable_folded = 0 : i64
func.func @const_enable(%clk: !pyc.clock, %rst: !pyc.reset, %in: i8) -> i8 {
  %c0 = arith.constant 0 : i8
  %one = arith.constant 1 : i1
  %en = pyc.wire : i1
  // CHECK-NOT: pyc.mux
  // CHECK: pyc.reg %{{[^,]+}}, %{{[^,]+}}, %{{[^,]+}}, %{{[^,]+}}, %{{[^,]+}} {pyc.loop_id = 0 : i64} : i8
  %q = pyc.reg %clk, %rst, %en, %in, %c0 : i8
  pyc.assign %en, %one : i1
  // CHECK: return %{{.*}} : i8
  return %q : i8
}

// Tap depth d reads stage d counted from the delay line input.
// CHECK-LABEL: func.func @delay_line_enable
// CHECK-SAME: pyc.stats.delay_line_expanded = 1 : i64
// CHECK-SAME: pyc.stats.loop_lanes = 3 : i64
// CHECK-SAME: pyc.stats.reg_enable_folded = 3 : i64
// TWICE-LABEL: func.func @delay_line_enable
// TWICE-COUNT-3: pyc.mux
// TWICE-NOT: pyc.mux
func.func @delay_line_enable(%clk: !pyc.clock, %rst: !pyc.reset, %en: i1, %in: i8) -> (i8, i8) {
  %c0 = arith.constant 0 : i8
  %d = pyc.delay_line %clk, %rst, %en, %in, %c0 {depth = 3 : i64} : i8
  %t = pyc.delay_tap %d {depth = 2 : i64} : i8
  // CHECK-NOT: pyc.delay_line
  // CHECK-NOT: pyc.delay_tap
  // CHECK: %[[h0:.*]] = pyc.wire : i8
  // CHECK: %[[s0:.*]] = pyc.reg %{{[^,]+}}, %{{[^,]+}}, %{{[^,]+}}, %[[h0]], %{{[^,]+}} {pyc.loop_id = 0 : i64} : i8
  // CHECK: %[[m0:.*]] = pyc.mux %{{[^,]+}}, %{{[^,]+}}, %[[s0]] : i1, i8, i8 -> i8
  // CHECK: pyc.assign %[[h0]], %[[m0]] : i8
  // CHECK: %[[h1:.*]] = pyc.wire : i8
  // CHECK: %[[s1:.*]] = pyc.reg %{{[^,]+}}, %{{[^,]+}}, %{{[^,]+}}, %[[h1]], %{{[^,]+}} {pyc.loop_id = 0 : i64} : i8
  // CHECK: %[[m1:.*]] = pyc.mux %{{[^,]+}}, %[[s0]], %[[s1]] : i1, i8, i8 -> i8
  // CHECK: pyc.assign %[[h1]], %[[m1]] : i8
  // CHECK: %[[h2:.*]] = pyc.wire : i8
  // CHECK: %[[s2:.*]] = pyc.reg %{{[^,]+}}, %{{[^,]+}}, %{{[^,]+}}, %[[h2]], %{{[^,]+}} {pyc.loop_id = 0 : i64} : i8
  // CHECK: %[[m2:.*]] = pyc.mux %{{[^,]+}}, %[[s1]], %[[s2]] : i1, i8, i8 -> i8
  // CHECK: pyc.assign %[[h2]], %[[m2]] : i8
  // CHECK: return %[[s2]], %[[s1]] : i8, i8
  return %d, %t : i8, i8
}

// A delay line with a constant enable keeps the compact delay-line form.
// CHECK-LABEL: func.func @delay_line_const_enable
// TWICE-LABEL: func.func @delay_line_const_enable
// TWICE-NOT: pyc.mux
// TWICE-NOT: pyc.reg
// CHECK-SAME: pyc.stats.delay_line_expanded = 0 : i64
// CHECK-SAME: pyc.stats.reg_enable_folded = 0 : i64
func.func @delay_line_const_enable(%clk: !pyc.clock, %rst: !pyc.reset, %in: i8) -> i8 {
  %c0 = arith.constant 0 : i8
  %en = arith.constant 1 : i1
  %d = pyc.delay_line %clk, %rst, %en, %in, %c0 {depth = 2 : i64} : i8
  %t = pyc.delay_tap %d {depth = 1 : i64} : i8
  // CHECK-NOT: pyc.mux
  // CHECK: pyc.delay_line %{{[^,]+}}, %{{[^,]+}}, %{{[^,]+}}, %{{[^,]+}}, %{{[^,]+}} {depth = 2 : i64, pyc.loop_id = 0 : i64} : i8
  // CHECK: pyc.delay_tap %{{.*}} {depth = 1 : i64} : i8
  // CHECK: return %{{.*}} : i8
  return %t : i8
}
