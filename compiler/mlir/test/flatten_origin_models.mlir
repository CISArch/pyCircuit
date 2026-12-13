// Hierarchical fixture for flatten/state-loop equivalence: `leaf` owns a
// two-deep register chain, `mid` and `top` each own one register and instantiate
// the level below, so flattening has to keep the innermost origin.
//
// Flatten stamps the originating module on state ops, and loop grouping keys
// on it so the flattened IR keeps per-module loops. Run with:
//   pyc-opt flatten_origin_models.mlir --pass-pipeline='builtin.module(pyc-flatten-instances)'
//   pyc-opt flatten_origin_models.mlir --pass-pipeline='builtin.module(pyc-flatten-instances,pyc-check-flatten-origin,func.func(pyc-state-loop-partition))'
//
// FLAT: pyc.flatten.origins = ["leaf", "mid"]
// FLAT-LABEL: func.func @top
// FLAT-DAG: pyc.origin = "leaf"
// FLAT-DAG: pyc.origin = "mid"
// FLAT-DAG: pyc.origin = "top"
// LOOP: pyc.flatten.origins = ["leaf", "mid"]
// LOOP-LABEL: func.func @top
// LOOP-SAME: pyc.stats.loop_groups = 3 : i64
// LOOP: {pyc.loop_id = 0 : i64, pyc.origin = "leaf"}
// LOOP: {pyc.loop_id = 1 : i64, pyc.origin = "mid"}
// LOOP: {pyc.loop_id = 2 : i64, pyc.origin = "top"}
module attributes {pyc.top = @top, pyc.frontend.contract = "pycircuit"} {
  func.func @leaf(%clk: !pyc.clock, %rst: !pyc.reset, %en: i1, %in: i8) -> i8
attributes {arg_names = ["clk", "rst", "en", "in"], result_names = ["out"],
            pyc.kind = "module", pyc.inline = "false", pyc.params = "{}",
            pyc.base = "leaf",
            pyc.struct.metrics = "{\"ast_node_count\":0,\"collection_count\":0,\"collection_instance_count\":0,\"estimated_inline_cost\":0,\"hardware_call_count\":0,\"instance_count\":0,\"loop_count\":0,\"module_call_count\":0,\"module_family_collection_count\":0,\"repeat_pressure\":0,\"repeated_body_clusters\":[],\"source_loc\":0,\"state_alloc_count\":0,\"state_call_count\":0}",
            pyc.struct.collections = "[]", pyc.value_params = [],
            pyc.value_param_types = []} {
    %init = pyc.constant 0 : i8
    %q0 = pyc.reg %clk, %rst, %en, %in, %init : i8
    %q1 = pyc.reg %clk, %rst, %en, %q0, %init : i8
    func.return %q1 : i8
  }

  func.func @mid(%clk: !pyc.clock, %rst: !pyc.reset, %en: i1, %in: i8) -> i8
attributes {arg_names = ["clk", "rst", "en", "in"], result_names = ["out"],
            pyc.kind = "module", pyc.inline = "false", pyc.params = "{}",
            pyc.base = "mid",
            pyc.struct.metrics = "{\"ast_node_count\":0,\"collection_count\":0,\"collection_instance_count\":0,\"estimated_inline_cost\":0,\"hardware_call_count\":0,\"instance_count\":1,\"loop_count\":0,\"module_call_count\":1,\"module_family_collection_count\":0,\"repeat_pressure\":0,\"repeated_body_clusters\":[],\"source_loc\":0,\"state_alloc_count\":0,\"state_call_count\":0}",
            pyc.struct.collections = "[]", pyc.value_params = [],
            pyc.value_param_types = []} {
    %init = pyc.constant 0 : i8
    %sub = pyc.instance %clk, %rst, %en, %in {callee = @leaf, name = "u_leaf"} : (!pyc.clock, !pyc.reset, i1, i8) -> i8
    %q = pyc.reg %clk, %rst, %en, %sub, %init : i8
    func.return %q : i8
  }

  func.func @top(%clk: !pyc.clock, %rst: !pyc.reset, %en: i1, %in: i8) -> i8
attributes {arg_names = ["clk", "rst", "en", "in"], result_names = ["out"],
            pyc.kind = "module", pyc.inline = "false", pyc.params = "{}",
            pyc.base = "top",
            pyc.struct.metrics = "{\"ast_node_count\":0,\"collection_count\":0,\"collection_instance_count\":0,\"estimated_inline_cost\":0,\"hardware_call_count\":0,\"instance_count\":1,\"loop_count\":0,\"module_call_count\":1,\"module_family_collection_count\":0,\"repeat_pressure\":0,\"repeated_body_clusters\":[],\"source_loc\":0,\"state_alloc_count\":0,\"state_call_count\":0}",
            pyc.struct.collections = "[]", pyc.value_params = [],
            pyc.value_param_types = []} {
    %init = pyc.constant 0 : i8
    %sub = pyc.instance %clk, %rst, %en, %in {callee = @mid, name = "u_mid"} : (!pyc.clock, !pyc.reset, i1, i8) -> i8
    %q = pyc.reg %clk, %rst, %en, %sub, %init : i8
    func.return %q : i8
  }
}
