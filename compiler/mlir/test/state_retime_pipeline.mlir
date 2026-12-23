// RUN: pyc-opt %s --pass-pipeline='builtin.module(func.func(pyc-retime-pipelines))' | FileCheck %s --check-prefix=RETIME
// RUN: pyc-opt %s --pass-pipeline='builtin.module(func.func(pyc-retime-pipelines{forward=true}, pyc-combine-delay-chains), pyc-check-comb-cycles)' | FileCheck %s --check-prefix=FWD
// RETIME-LABEL: func.func @unary_pipeline
// RETIME-SAME: pyc.stats.retime_regions_rewritten = 1 : i64
// RETIME-SAME: pyc.stats.retime_regs_rewritten = 3 : i64
// RETIME-SAME: pyc.stats.retime_state_primitives_removed = 2 : i64
// RETIME: %[[LINE:.*]] = pyc.delay_line
// RETIME-SAME: depth = 3 : i64
// RETIME: %[[TAP1:.*]] = pyc.delay_tap %[[LINE]]
// RETIME-SAME: depth = 1 : i64
// RETIME: %[[SIDE0:.*]] = pyc.xor %[[TAP1]]
// RETIME: %[[TAP2:.*]] = pyc.delay_tap %[[LINE]]
// RETIME-SAME: depth = 2 : i64
// RETIME: %[[MID:.*]] = pyc.add %[[TAP2]]
// RETIME: %[[TAIL0:.*]] = pyc.add %[[LINE]]
// RETIME: %[[TAIL:.*]] = pyc.xor %[[TAIL0]]
// RETIME-NOT: pyc.reg
// RETIME: return %[[SIDE0]], %[[MID]], %[[TAIL]]

// RETIME-LABEL: func.func @different_widths
// RETIME: %[[WLINE:.*]] = pyc.delay_line
// RETIME-SAME: depth = 2 : i64
// RETIME-SAME: : i8
// RETIME: %[[WTAP:.*]] = pyc.zext %[[WLINE]]
// RETIME: return %[[WTAP]] : i16
// RETIME-NOT: pyc.reg

// RETIME-LABEL: func.func @pipeline_state_fanout
// RETIME-SAME: pyc.stats.retime_regions_rewritten = 1 : i64
// RETIME: %[[FLINE:.*]] = pyc.delay_line
// RETIME-SAME: depth = 2 : i64
// RETIME: %[[FTAP:.*]] = pyc.delay_tap %[[FLINE]]
// RETIME-SAME: depth = 1 : i64
// RETIME: %[[FADD:.*]] = pyc.add %[[FLINE]]
// RETIME: %[[BRANCH:.*]] = pyc.reg
// RETIME-SAME: %[[FTAP]]
// RETIME: return %[[FADD]], %[[BRANCH]] : i8, i8

// RETIME-LABEL: func.func @common_delay_sink
// RETIME-SAME: pyc.stats.retime_common_delay_sinks = 1 : i64
// RETIME-SAME: pyc.stats.retime_state_bits_removed = 15 : i64
// RETIME: %[[CMP:.*]] = pyc.ult
// RETIME: %[[CINIT:.*]] = pyc.constant 1 : i1
// RETIME: %[[CREG:.*]] = pyc.reg
// RETIME-SAME: %[[CMP]], %[[CINIT]]
// RETIME-SAME: pyc.optimized_by = "retime_common_delay_sink"
// RETIME-NOT: pyc.reg{{.*}} : i8
// RETIME: return %[[CREG]] : i1

// RETIME-LABEL: func.func @common_depth2_sink
// RETIME-SAME: pyc.stats.retime_common_delay_sinks = 1 : i64
// RETIME-SAME: pyc.stats.retime_state_bits_removed = 30 : i64
// RETIME: %[[EQ:.*]] = pyc.eq
// RETIME: %[[DINIT:.*]] = pyc.constant 1 : i1
// RETIME: %[[DLINE:.*]] = pyc.delay_line
// RETIME-SAME: %[[EQ]], %[[DINIT]]
// RETIME-SAME: depth = 2 : i64
// RETIME-NOT: pyc.delay_line{{.*}} : i8
// RETIME: return %[[DLINE]] : i1

// RETIME-LABEL: func.func @reject_common_sink_fanout
// RETIME-COUNT-2: pyc.reg
// RETIME-NOT: retime_common_delay_sink

// RETIME-LABEL: func.func @reject_common_sink_feedback
// RETIME: pyc.reg
// RETIME-NOT: retime_common_delay_sink

// RETIME-LABEL: func.func @reject_pipeline_feedback
// RETIME-COUNT-2: pyc.reg
// RETIME-NOT: retime_pipeline_history

// RETIME-LABEL: func.func @reject_dynamic_operand
// RETIME-COUNT-2: pyc.reg
// RETIME-NOT: pyc.delay_line

// RETIME-LABEL: func.func @reject_init_mismatch
// RETIME-SAME: pyc.stats.retime_blocked_init = 1 : i64
// RETIME-COUNT-2: pyc.reg
// RETIME-NOT: pyc.delay_line

// RETIME-LABEL: func.func @reject_enable_mismatch
// RETIME-COUNT-2: pyc.reg
// RETIME-NOT: pyc.delay_line

// RETIME-LABEL: func.func @preserve_named
// RETIME: pyc.delay_line
// RETIME: pyc.alias
// RETIME-SAME: pyc.name = "stage0"
// RETIME-NOT: pyc.reg
// RETIME-LABEL: func.func @named_common_sink
// RETIME: pyc.name = "lhs_hist"
// RETIME: pyc.name = "rhs_hist"
// RETIME: pyc.optimized_by = "retime_common_delay_sink"

// Forward retiming: registers move across downstream combinational ops, are
// duplicated at fanout, merge at fan-in, and leave cascades for chain folding.

// FWD-LABEL: func.func @forward_serial_logic
// FWD-SAME: pyc.stats.retime_forward_pushes = 2 : i64
// FWD-SAME: pyc.stats.retime_forward_sources_removed = 2 : i64
// FWD-SAME: pyc.stats.retime_forward_unsettled = 0 : i64
// FWD: %[[N:.*]] = pyc.xor %{{.*}}, %{{.*}} : i8, i8 -> i8
// FWD-NEXT: %[[G1:.*]] = pyc.add %[[N]], %{{.*}} : i8, i8 -> i8
// FWD-NEXT: %[[G2:.*]] = pyc.xor %[[G1]], %{{.*}} : i8, i8 -> i8
// FWD-NEXT: %[[C3:.*]] = pyc.constant 3 : i8
// FWD-NEXT: %[[R:.*]] = pyc.reg %{{.*}}, %{{.*}}, %{{.*}}, %[[G2]], %[[C3]] {pyc.optimized_by = "retime_forward"} : i8
// FWD-NEXT: return %[[R]] : i8
// FWD-NOT: pyc.reg

// FWD-LABEL: func.func @forward_direct_chain
// FWD-SAME: pyc.stats.retime_forward_pushes = 0 : i64
// FWD-COUNT-2: pyc.reg
// FWD: return %{{.*}} : i8
// FWD-NOT: pyc.delay_line

// FWD-LABEL: func.func @forward_pipeline_merges
// FWD-SAME: pyc.stats.retime_forward_pushes = 3 : i64
// FWD: %[[N2:.*]] = pyc.xor %{{.*}}, %{{.*}} : i8, i8 -> i8
// FWD-NEXT: %[[N3:.*]] = pyc.add %[[N2]], %{{.*}} : i8, i8 -> i8
// FWD: %[[DL:.*]] = pyc.delay_line %{{.*}}, %{{.*}}, %{{.*}}, %[[N3]]
// FWD-SAME: depth = 2 : i64
// FWD: return %[[DL]] : i8
// FWD-NOT: pyc.reg

// FWD-LABEL: func.func @forward_fanout
// FWD-SAME: %{{[^,]+}}, %{{[^,]+}}, %{{[^,]+}}, %[[IN:[^,]+]]: i8) -> (i8, i8)
// FWD-SAME: pyc.stats.retime_forward_pushes = 2 : i64
// FWD-SAME: pyc.stats.retime_forward_sources_removed = 1 : i64
// FWD-NOT: pyc.reg %{{.*}}, %{{.*}}, %{{.*}}, %[[IN]],
// FWD: %[[G1:.*]] = pyc.xor %[[IN]], %{{.*}} : i8, i8 -> i8
// FWD-NEXT: %[[R1:.*]] = pyc.reg %{{.*}}, %{{.*}}, %{{.*}}, %[[G1]], %{{.*}} {pyc.optimized_by = "retime_forward"} : i8
// FWD-NEXT: %[[G2:.*]] = pyc.add %[[IN]], %{{.*}} : i8, i8 -> i8
// FWD-NEXT: %[[R2:.*]] = pyc.reg %{{.*}}, %{{.*}}, %{{.*}}, %[[G2]], %{{.*}} {pyc.optimized_by = "retime_forward"} : i8
// FWD-NEXT: return %[[R1]], %[[R2]] : i8, i8

// FWD-LABEL: func.func @forward_reconverge
// FWD-SAME: %[[X:[^,]+]]: i8, %[[Y:[^,]+]]: i8) -> i8
// FWD-SAME: pyc.stats.retime_forward_pushes = 3 : i64
// FWD-SAME: pyc.stats.retime_forward_sources_removed = 4 : i64
// FWD: %[[G1:.*]] = pyc.xor %[[X]], %{{.*}} : i8, i8 -> i8
// FWD-NEXT: %[[G2:.*]] = pyc.add %[[Y]], %{{.*}} : i8, i8 -> i8
// FWD-NEXT: %[[H:.*]] = pyc.and %[[G1]], %[[G2]] : i8, i8 -> i8
// FWD-NEXT: %[[C0:.*]] = pyc.constant 0 : i8
// FWD-NEXT: %[[RC:.*]] = pyc.reg %{{.*}}, %{{.*}}, %{{.*}}, %[[H]], %[[C0]] {pyc.optimized_by = "retime_forward"} : i8
// FWD-NEXT: return %[[RC]] : i8

// FWD-LABEL: func.func @forward_unregistered_input
// FWD-SAME: %[[IN:[^,]+]]: i8, %[[SEL:[^,]+]]: i1, %[[IN2:[^,]+]]: i8) -> i8
// FWD-SAME: pyc.stats.retime_forward_pushes = 0 : i64
// FWD: %[[Q:.*]] = pyc.reg %{{.*}}, %{{.*}}, %{{.*}}, %[[IN]], %{{.*}} : i8
// FWD-NEXT: %[[M:.*]] = pyc.mux %[[SEL]], %[[Q]], %[[IN2]] : i1, i8, i8 -> i8
// FWD-NEXT: return %[[M]] : i8

// FWD-LABEL: func.func @forward_enable_mismatch
// FWD-SAME: pyc.stats.retime_forward_blocked_class = 1 : i64
// FWD-SAME: pyc.stats.retime_forward_pushes = 0 : i64
// FWD-COUNT-2: pyc.reg
// FWD: return %{{.*}} : i8

// FWD-LABEL: func.func @forward_loop
// FWD-SAME: pyc.stats.retime_forward_pushes = 0 : i64
// FWD-COUNT-1: pyc.reg
// FWD: pyc.assign %{{.*}}, %{{.*}} : i8
// FWD-NEXT: return %{{.*}} : i8

// FWD-LABEL: func.func @forward_init_mismatch
// FWD-SAME: %[[IN:[^,]+]]: i8) -> i8
// FWD-SAME: pyc.stats.retime_forward_pushes = 1 : i64
// FWD: %[[N:.*]] = pyc.add %[[IN]], %{{.*}} : i8, i8 -> i8
// FWD-NEXT: %[[G:.*]] = pyc.add %[[N]], %{{.*}} : i8, i8 -> i8
// FWD-NEXT: %[[R:.*]] = pyc.reg %{{.*}}, %{{.*}}, %{{.*}}, %[[G]], %{{.*}} {pyc.optimized_by = "retime_forward"} : i8
// FWD-NEXT: %[[Q2:.*]] = pyc.reg %{{.*}}, %{{.*}}, %{{.*}}, %[[R]], %{{.*}} : i8
// FWD-NEXT: return %[[Q2]] : i8
// FWD-NOT: pyc.delay_line

// FWD-LABEL: func.func @forward_bitfield_split
// FWD-SAME: %[[IN:[^,]+]]: i8) -> (i4, i4)
// FWD-SAME: pyc.stats.retime_forward_pushes = 4 : i64
// FWD-NOT: pyc.reg %{{.*}}, %{{.*}}, %{{.*}}, %[[IN]],
// FWD: %[[LOW:.*]] = pyc.extract %[[IN]] {lsb = 0 : i64, msb = 3 : i64} : i8 -> i4
// FWD-NEXT: %[[HIGH:.*]] = pyc.extract %[[IN]] {lsb = 4 : i64, msb = 7 : i64} : i8 -> i4
// FWD-NEXT: %[[G:.*]] = pyc.add %[[LOW]], %{{.*}} : i4, i4 -> i4
// FWD-NEXT: %[[C6:.*]] = pyc.constant 6 : i4
// FWD-NEXT: %[[RG:.*]] = pyc.reg %{{.*}}, %{{.*}}, %{{.*}}, %[[G]], %[[C6]] {pyc.optimized_by = "retime_forward"} : i4
// FWD-NEXT: %[[H:.*]] = pyc.xor %[[HIGH]], %{{.*}} : i4, i4 -> i4
// FWD-NEXT: %[[C11:.*]] = pyc.constant 11 : i4
// FWD-NEXT: %[[RH:.*]] = pyc.reg %{{.*}}, %{{.*}}, %{{.*}}, %[[H]], %[[C11]] {pyc.optimized_by = "retime_forward"} : i4
// FWD-NEXT: return %[[RG]], %[[RH]] : i4, i4

// FWD-LABEL: func.func @forward_named_source
// FWD-SAME: %[[IN:[^,]+]]: i8) -> i8
// FWD-SAME: pyc.stats.retime_forward_pushes = 1 : i64
// FWD-SAME: pyc.stats.retime_forward_sources_removed = 0 : i64
// FWD: %[[Q:.*]] = pyc.reg %{{.*}}, %{{.*}}, %{{.*}}, %[[IN]], %{{.*}} : i8
// FWD-NEXT: %[[NAMED:.*]] = pyc.alias %[[Q]] {pyc.name = "state_q"} : i8
// FWD-NEXT: %[[G:.*]] = pyc.xor %[[IN]], %{{.*}} : i8, i8 -> i8
// FWD-NEXT: %[[C0:.*]] = pyc.constant 0 : i8
// FWD-NEXT: %[[R:.*]] = pyc.reg %{{.*}}, %{{.*}}, %{{.*}}, %[[G]], %[[C0]] {pyc.optimized_by = "retime_forward"} : i8
// FWD-NEXT: return %[[R]] : i8

// FWD-LABEL: func.func @forward_nonconstant_init
// FWD-SAME: pyc.stats.retime_forward_blocked_init = 1 : i64
// FWD-SAME: pyc.stats.retime_forward_pushes = 0 : i64
// FWD-COUNT-1: pyc.reg
// FWD: return %{{.*}} : i8

// FWD-LABEL: func.func @forward_line_source
// FWD-SAME: %[[X:[^,]+]]: i8, %[[Y:[^,]+]]: i8) -> i8
// FWD-SAME: pyc.stats.retime_forward_pushes = 1 : i64
// FWD: %[[RA:.*]] = pyc.reg %{{.*}}, %{{.*}}, %{{.*}}, %[[X]], %{{.*}} : i8
// FWD-NEXT: %[[S:.*]] = pyc.and %[[RA]], %[[Y]] : i8, i8 -> i8
// FWD-NEXT: %[[R:.*]] = pyc.reg %{{.*}}, %{{.*}}, %{{.*}}, %[[S]], %{{.*}} {pyc.optimized_by = "retime_forward"} : i8
// FWD-NEXT: return %[[R]] : i8
// FWD-NOT: pyc.delay_line

// FWD-LABEL: func.func @forward_line_side_use
// FWD-SAME: %[[X:[^,]+]]: i8, %[[Y:[^,]+]]: i8) -> (i8, i8)
// FWD-SAME: pyc.stats.retime_forward_pushes = 3 : i64
// FWD: %[[RA:.*]] = pyc.reg %{{.*}}, %{{.*}}, %{{.*}}, %[[X]], %{{.*}} : i8
// FWD-NEXT: %[[S:.*]] = pyc.and %[[RA]], %[[Y]] : i8, i8 -> i8
// FWD-NEXT: %[[R1:.*]] = pyc.reg %{{.*}}, %{{.*}}, %{{.*}}, %[[S]], %{{.*}} {pyc.optimized_by = "retime_forward"} : i8
// FWD-NEXT: %[[SIDE:.*]] = pyc.xor %[[X]], %{{.*}} : i8, i8 -> i8
// FWD-NEXT: %[[DL:.*]] = pyc.delay_line %{{.*}}, %{{.*}}, %{{.*}}, %[[SIDE]]
// FWD-SAME: depth = 2 : i64
// FWD-NEXT: return %[[R1]], %[[DL]] : i8, i8
// FWD-NOT: pyc.delay_tap

module {
  func.func @unary_pipeline(
      %clk: !pyc.clock, %rst: !pyc.reset, %en: i1, %in: i8)
      -> (i8, i8, i8) {
    %zero = pyc.constant 0 : i8
    %one = pyc.constant 1 : i8
    %q0 = pyc.reg %clk, %rst, %en, %in, %zero : i8
    %side0 = pyc.xor %q0, %one : i8, i8 -> i8
    %add = pyc.add %q0, %one : i8, i8 -> i8
    %q1 = pyc.reg %clk, %rst, %en, %add, %one : i8
    %xor = pyc.xor %q1, %one : i8, i8 -> i8
    %q2 = pyc.reg %clk, %rst, %en, %xor, %zero : i8
    func.return %side0, %q1, %q2 : i8, i8, i8
  }

  func.func @different_widths(
      %clk: !pyc.clock, %rst: !pyc.reset, %en: i1, %in: i8) -> i16 {
    %zero8 = pyc.constant 0 : i8
    %zero16 = pyc.constant 0 : i16
    %q0 = pyc.reg %clk, %rst, %en, %in, %zero8 : i8
    %wide = pyc.zext %q0 : i8 -> i16
    %q1 = pyc.reg %clk, %rst, %en, %wide, %zero16 : i16
    func.return %q1 : i16
  }

  func.func @pipeline_state_fanout(
      %clk: !pyc.clock, %rst: !pyc.reset, %en: i1, %in: i8)
      -> (i8, i8) {
    %zero = pyc.constant 0 : i8
    %one = pyc.constant 1 : i8
    %q0 = pyc.reg %clk, %rst, %en, %in, %zero : i8
    %next = pyc.add %q0, %one : i8, i8 -> i8
    %q1 = pyc.reg %clk, %rst, %en, %next, %one : i8
    %branch = pyc.reg %clk, %rst, %en, %q0, %zero : i8
    func.return %q1, %branch : i8, i8
  }

  func.func @common_delay_sink(
      %clk: !pyc.clock, %rst: !pyc.reset, %en: i1, %lhs: i8, %rhs: i8)
      -> i1 {
    %lhsInit = pyc.constant 3 : i8
    %rhsInit = pyc.constant 9 : i8
    %lq = pyc.reg %clk, %rst, %en, %lhs, %lhsInit : i8
    %rq = pyc.reg %clk, %rst, %en, %rhs, %rhsInit : i8
    %less = pyc.ult %lq, %rq : i8, i8 -> i1
    func.return %less : i1
  }

  func.func @common_depth2_sink(
      %clk: !pyc.clock, %rst: !pyc.reset, %en: i1, %lhs: i8, %rhs: i8)
      -> i1 {
    %zero = pyc.constant 0 : i8
    %lq = pyc.delay_line %clk, %rst, %en, %lhs, %zero {depth = 2 : i64} : i8
    %rq = pyc.delay_line %clk, %rst, %en, %rhs, %zero {depth = 2 : i64} : i8
    %equal = pyc.eq %lq, %rq : i8, i8 -> i1
    func.return %equal : i1
  }

  func.func @reject_common_sink_fanout(
      %clk: !pyc.clock, %rst: !pyc.reset, %en: i1, %lhs: i8, %rhs: i8)
      -> (i8, i1) {
    %zero = pyc.constant 0 : i8
    %lq = pyc.reg %clk, %rst, %en, %lhs, %zero : i8
    %rq = pyc.reg %clk, %rst, %en, %rhs, %zero : i8
    %less = pyc.ult %lq, %rq : i8, i8 -> i1
    func.return %lq, %less : i8, i1
  }

  func.func @reject_common_sink_feedback(
      %clk: !pyc.clock, %rst: !pyc.reset, %en: i1) -> i4 {
    %zero = pyc.constant 0 : i8
    %wire = pyc.wire : i8
    %q = pyc.reg %clk, %rst, %en, %wire, %zero : i8
    %low = pyc.extract %q {lsb = 0 : i64, msb = 3 : i64} : i8 -> i4
    %next = pyc.zext %low : i4 -> i8
    pyc.assign %wire, %next : i8
    func.return %low : i4
  }

  func.func @reject_pipeline_feedback(
      %clk: !pyc.clock, %rst: !pyc.reset, %en: i1) -> i8 {
    %zero = pyc.constant 0 : i8
    %one = pyc.constant 1 : i8
    %wire = pyc.wire : i8
    %q0 = pyc.reg %clk, %rst, %en, %wire, %zero : i8
    pyc.assign %wire, %q0 : i8
    %next = pyc.add %q0, %one : i8, i8 -> i8
    %q1 = pyc.reg %clk, %rst, %en, %next, %one : i8
    func.return %q1 : i8
  }

  func.func @reject_dynamic_operand(
      %clk: !pyc.clock, %rst: !pyc.reset, %en: i1, %in: i8, %side: i8)
      -> i8 {
    %zero = pyc.constant 0 : i8
    %q0 = pyc.reg %clk, %rst, %en, %in, %zero : i8
    %add = pyc.add %q0, %side : i8, i8 -> i8
    %q1 = pyc.reg %clk, %rst, %en, %add, %zero : i8
    func.return %q1 : i8
  }

  func.func @reject_init_mismatch(
      %clk: !pyc.clock, %rst: !pyc.reset, %en: i1, %in: i8) -> i8 {
    %zero = pyc.constant 0 : i8
    %one = pyc.constant 1 : i8
    %q0 = pyc.reg %clk, %rst, %en, %in, %zero : i8
    %add = pyc.add %q0, %one : i8, i8 -> i8
    %q1 = pyc.reg %clk, %rst, %en, %add, %zero : i8
    func.return %q1 : i8
  }

  func.func @reject_enable_mismatch(
      %clk: !pyc.clock, %rst: !pyc.reset, %en0: i1, %en1: i1, %in: i8)
      -> i8 {
    %zero = pyc.constant 0 : i8
    %q0 = pyc.reg %clk, %rst, %en0, %in, %zero : i8
    %inv = pyc.not %q0 : i8
    %q1 = pyc.reg %clk, %rst, %en1, %inv, %zero : i8
    func.return %q1 : i8
  }

  func.func @preserve_named(
      %clk: !pyc.clock, %rst: !pyc.reset, %en: i1, %in: i8) -> i8 {
    %zero = pyc.constant 0 : i8
    %ones = pyc.constant 255 : i8
    %q0 = pyc.reg %clk, %rst, %en, %in, %zero {pyc.name = "stage0"} : i8
    %inv = pyc.xor %q0, %ones : i8, i8 -> i8
    %q1 = pyc.reg %clk, %rst, %en, %inv, %ones : i8
    func.return %q1 : i8
  }

  func.func @named_common_sink(
      %clk: !pyc.clock, %rst: !pyc.reset, %en: i1, %lhs: i8, %rhs: i8)
      -> i1 {
    %lhsInit = pyc.constant 3 : i8
    %rhsInit = pyc.constant 9 : i8
    %lq = pyc.reg %clk, %rst, %en, %lhs, %lhsInit {pyc.name = "lhs_hist"} : i8
    %rq = pyc.reg %clk, %rst, %en, %rhs, %rhsInit {pyc.name = "rhs_hist"} : i8
    %less = pyc.ult %lq, %rq : i8, i8 -> i1
    func.return %less : i1
  }

  func.func @forward_serial_logic(
      %clk: !pyc.clock, %rst: !pyc.reset, %en: i1, %in: i8) -> i8 {
    %c1 = pyc.constant 1 : i8
    %c16 = pyc.constant 16 : i8
    %c2 = pyc.constant 2 : i8
    %zero = pyc.constant 0 : i8
    %f1 = pyc.add %in, %c1 : i8, i8 -> i8
    %n = pyc.xor %f1, %c16 : i8, i8 -> i8
    %q = pyc.reg %clk, %rst, %en, %n, %zero : i8
    %g1 = pyc.add %q, %c2 : i8, i8 -> i8
    %g2 = pyc.xor %g1, %c1 : i8, i8 -> i8
    func.return %g2 : i8
  }

  func.func @forward_direct_chain(
      %clk: !pyc.clock, %rst: !pyc.reset, %en: i1, %in: i8) -> i8 {
    %one = pyc.constant 1 : i8
    %two = pyc.constant 2 : i8
    %n = pyc.add %in, %one : i8, i8 -> i8
    %q1 = pyc.reg %clk, %rst, %en, %n, %one : i8
    %q2 = pyc.reg %clk, %rst, %en, %q1, %two : i8
    func.return %q2 : i8
  }

  func.func @forward_pipeline_merges(
      %clk: !pyc.clock, %rst: !pyc.reset, %en: i1, %in: i8) -> i8 {
    %i1 = pyc.constant 3 : i8
    %five = pyc.constant 5 : i8
    %i2 = pyc.constant 8 : i8
    %c11 = pyc.constant 11 : i8
    %n1 = pyc.add %in, %five : i8, i8 -> i8
    %q1 = pyc.reg %clk, %rst, %en, %n1, %i1 : i8
    %n2 = pyc.xor %q1, %c11 : i8, i8 -> i8
    %q2 = pyc.reg %clk, %rst, %en, %n2, %i2 : i8
    %n3 = pyc.add %q2, %five : i8, i8 -> i8
    func.return %n3 : i8
  }

  func.func @forward_fanout(
      %clk: !pyc.clock, %rst: !pyc.reset, %en: i1, %in: i8) -> (i8, i8) {
    %one = pyc.constant 1 : i8
    %two = pyc.constant 2 : i8
    %zero = pyc.constant 0 : i8
    %q = pyc.reg %clk, %rst, %en, %in, %zero : i8
    %g1 = pyc.xor %q, %one : i8, i8 -> i8
    %g2 = pyc.add %q, %two : i8, i8 -> i8
    func.return %g1, %g2 : i8, i8
  }

  func.func @forward_reconverge(
      %clk: !pyc.clock, %rst: !pyc.reset, %en: i1, %x: i8, %y: i8) -> i8 {
    %i1 = pyc.constant 1 : i8
    %i2 = pyc.constant 2 : i8
    %c3 = pyc.constant 3 : i8
    %q1 = pyc.reg %clk, %rst, %en, %x, %i1 : i8
    %q2 = pyc.reg %clk, %rst, %en, %y, %i2 : i8
    %g1 = pyc.xor %q1, %c3 : i8, i8 -> i8
    %g2 = pyc.add %q2, %c3 : i8, i8 -> i8
    %h = pyc.and %g1, %g2 : i8, i8 -> i8
    func.return %h : i8
  }

  func.func @forward_unregistered_input(
      %clk: !pyc.clock, %rst: !pyc.reset, %en: i1, %in: i8, %sel: i1,
      %in2: i8) -> i8 {
    %zero = pyc.constant 0 : i8
    %q = pyc.reg %clk, %rst, %en, %in, %zero : i8
    %m = pyc.mux %sel, %q, %in2 : i1, i8, i8 -> i8
    func.return %m : i8
  }

  func.func @forward_enable_mismatch(
      %clk: !pyc.clock, %rst: !pyc.reset, %e1: i1, %e2: i1, %x: i8,
      %y: i8) -> i8 {
    %zero = pyc.constant 0 : i8
    %q1 = pyc.reg %clk, %rst, %e1, %x, %zero : i8
    %q2 = pyc.reg %clk, %rst, %e2, %y, %zero : i8
    %h = pyc.add %q1, %q2 : i8, i8 -> i8
    func.return %h : i8
  }

  func.func @forward_loop(%clk: !pyc.clock, %rst: !pyc.reset, %en: i1)
      -> i8 {
    %zero = pyc.constant 0 : i8
    %one4 = pyc.constant 1 : i4
    %wire = pyc.wire : i8
    %cnt = pyc.reg %clk, %rst, %en, %wire, %zero : i8
    %low = pyc.extract %cnt {lsb = 0 : i64, msb = 3 : i64} : i8 -> i4
    %inc = pyc.add %low, %one4 : i4, i4 -> i4
    %ext = pyc.zext %inc : i4 -> i8
    pyc.assign %wire, %ext : i8
    func.return %cnt : i8
  }

  func.func @forward_init_mismatch(
      %clk: !pyc.clock, %rst: !pyc.reset, %en: i1, %in: i8) -> i8 {
    %one = pyc.constant 1 : i8
    %five = pyc.constant 5 : i8
    %six = pyc.constant 6 : i8
    %nine = pyc.constant 9 : i8
    %n = pyc.add %in, %five : i8, i8 -> i8
    %q1 = pyc.reg %clk, %rst, %en, %n, %one : i8
    %g = pyc.add %q1, %five : i8, i8 -> i8
    %q2 = pyc.reg %clk, %rst, %en, %g, %nine : i8
    func.return %q2 : i8
  }

  func.func @forward_bitfield_split(
      %clk: !pyc.clock, %rst: !pyc.reset, %en: i1, %in: i8) -> (i4, i4) {
    %a5 = pyc.constant 165 : i8
    %one4 = pyc.constant 1 : i4
    %q = pyc.reg %clk, %rst, %en, %in, %a5 : i8
    %low = pyc.extract %q {lsb = 0 : i64, msb = 3 : i64} : i8 -> i4
    %high = pyc.extract %q {lsb = 4 : i64, msb = 7 : i64} : i8 -> i4
    %g = pyc.add %low, %one4 : i4, i4 -> i4
    %h = pyc.xor %high, %one4 : i4, i4 -> i4
    func.return %g, %h : i4, i4
  }

  func.func @forward_named_source(
      %clk: !pyc.clock, %rst: !pyc.reset, %en: i1, %in: i8) -> i8 {
    %one = pyc.constant 1 : i8
    %q = pyc.reg %clk, %rst, %en, %in, %one : i8
    %named = pyc.alias %q {pyc.name = "state_q"} : i8
    %g = pyc.xor %named, %one : i8, i8 -> i8
    func.return %g : i8
  }

  func.func @forward_nonconstant_init(
      %clk: !pyc.clock, %rst: !pyc.reset, %en: i1, %in: i8, %init: i8)
      -> i8 {
    %one = pyc.constant 1 : i8
    %q = pyc.reg %clk, %rst, %en, %in, %init : i8
    %g = pyc.xor %q, %one : i8, i8 -> i8
    func.return %g : i8
  }

  func.func @forward_line_source(
      %clk: !pyc.clock, %rst: !pyc.reset, %en: i1, %x: i8, %y: i8) -> i8 {
    %zero = pyc.constant 0 : i8
    %line = pyc.delay_line %clk, %rst, %en, %x, %zero {depth = 2 : i64} : i8
    %r = pyc.reg %clk, %rst, %en, %y, %zero : i8
    %s = pyc.and %line, %r : i8, i8 -> i8
    func.return %s : i8
  }

  func.func @forward_line_side_use(
      %clk: !pyc.clock, %rst: !pyc.reset, %en: i1, %x: i8, %y: i8)
      -> (i8, i8) {
    %zero = pyc.constant 0 : i8
    %c3 = pyc.constant 3 : i8
    %line = pyc.delay_line %clk, %rst, %en, %x, %zero {depth = 2 : i64} : i8
    %r = pyc.reg %clk, %rst, %en, %y, %zero : i8
    %s = pyc.and %line, %r : i8, i8 -> i8
    %side = pyc.xor %line, %c3 : i8, i8 -> i8
    func.return %s, %side : i8, i8
  }
}
