// Reg-loop control grouping must follow a wire to its single driver.
//
// This is the shape fuse-comb leaves behind in real frontends (Rocket: 55
// one-lane loops on four distinct enables). One comb result is assigned to
// several pyc.wires, each read as a register enable; the comb also reads a
// register Q, so the assigns must stay after the reads and no earlier pass
// folds the wires away. The registers therefore reach the emitter with
// distinct SSA operands for one control value, and the control-group key has
// to resolve a wire to its single driver to put them in one RegLoop.
//
// The gate fans out to four registers through three wires: %w0 directly,
// %w1 through one more hop and %w2 through the chain gate -> w2 -> w1
// (shared by two registers). Those four lanes belong in one RegLoop. %other
// gates the anchor through %wo: a genuinely different control, so that lane
// must stay in its own loop. check_state_loop_models.py asserts both facts on
// the emitted C++, and the fixture's loop/flat checksum equality covers the
// behaviour.
//
// The gate's value is en & in: its dependency on the anchor Q is a bit that
// is always zero, so the comb must sit after the registers without changing
// what the driver computes. The gated lanes form a chain off the anchor (each
// next value reads a previous Q), so retiming cannot move any of them across
// its enable, and the two controls are out of phase so a loop that read the
// wrong one diverges within a few cycles.
module attributes {pyc.top = @state_wire_fanout,
                   pyc.frontend.contract = "pycircuit"} {
  func.func @state_wire_fanout(
      %clk: !pyc.clock, %rst: !pyc.reset, %en: i1, %other: i1, %in: i1,
      %din: i8) -> (i8, i8, i8, i8, i8, i1, i8, i8, i8)
      attributes {arg_names = ["clk", "rst", "en", "other", "in", "din"],
                  result_names = ["qa", "qb", "qc", "qd", "qe", "gate", "da", "db", "dc"],
                  pyc.kind = "module", pyc.inline = "false", pyc.params = "{}",
                  pyc.base = "state_wire_fanout",
                  pyc.struct.metrics = "{\22ast_node_count\22:0,\22collection_count\22:0,\22collection_instance_count\22:0,\22estimated_inline_cost\22:0,\22hardware_call_count\22:0,\22instance_count\22:0,\22loop_count\22:0,\22module_call_count\22:0,\22module_family_collection_count\22:0,\22repeat_pressure\22:0,\22repeated_body_clusters\22:[],\22source_loc\22:0,\22state_alloc_count\22:0,\22state_call_count\22:0}",
                  pyc.struct.collections = "[]", pyc.value_params = [],
                  pyc.value_param_types = []} {
    %zero8 = pyc.constant 0 : i8
    %one8 = pyc.constant 1 : i8
    %two8 = pyc.constant 2 : i8
    %three8 = pyc.constant 3 : i8
    // Wires the registers read as enables.
    %w0 = pyc.wire : i1
    %w1 = pyc.wire : i1
    %w2 = pyc.wire : i1
    // A control driven by a different source: never merges with the gate.
    %wo = pyc.wire : i1
    // qe is the anchor: gated by %other through its own wire, so it is its
    // own control group, and it takes a state-free input so the chain
    // carries new data every cycle it is enabled.
    %qe = pyc.reg %clk, %rst, %wo, %din, %zero8 : i8
    // qa reads the gate through %w0.
    %d1 = pyc.add %qe, %one8 : i8, i8 -> i8
    %qa = pyc.reg %clk, %rst, %w0, %d1, %one8 : i8
    // qb reads the one-hop alias %w1.
    %d2 = pyc.add %qa, %two8 : i8, i8 -> i8
    %qb = pyc.reg %clk, %rst, %w1, %d2, %two8 : i8
    // qc and qd read %w2, the head of the chain.
    %d3 = pyc.xor %qb, %three8 : i8, i8 -> i8
    %qc = pyc.reg %clk, %rst, %w2, %d3, %three8 : i8
    %d4 = pyc.add %qc, %one8 : i8, i8 -> i8
    %qd = pyc.reg %clk, %rst, %w2, %d4, %zero8 : i8
    // Three delay lines of one depth share the same control through the same
    // three wires: DelayLoop grouping uses the same key and must also put
    // them in one loop. Their outputs are returned so they stay live.
    %da = pyc.delay_line %clk, %rst, %w0, %qa, %one8 {depth = 3 : i64} : i8
    %db = pyc.delay_line %clk, %rst, %w1, %qb, %two8 {depth = 3 : i64} : i8
    %dc = pyc.delay_line %clk, %rst, %w2, %qc, %three8 {depth = 3 : i64} : i8
    // The gate reads the anchor Q, so the comb sits after the registers and
    // the assigns below cannot be hoisted above the reads.
    %gate = "pyc.comb"(%en, %in, %qe) ({
    ^bb0(%a: i1, %b: i1, %q: i8):
      %g = "pyc.and"(%a, %b) : (i1, i1) -> i1
      %dbl = "pyc.add"(%q, %q) : (i8, i8) -> i8
      %low = "pyc.trunc"(%dbl) : (i8) -> i1
      %gg = "pyc.or"(%g, %low) : (i1, i1) -> i1
      "pyc.yield"(%gg) : (i1) -> ()
    }) : (i1, i1, i8) -> i1
    pyc.assign %w0, %gate : i1
    pyc.assign %w2, %gate : i1
    pyc.assign %w1, %w2 : i1
    pyc.assign %wo, %other : i1
    func.return %qa, %qb, %qc, %qd, %qe, %gate, %da, %db, %dc : i8, i8, i8, i8, i8, i1, i8, i8, i8
  }
}
