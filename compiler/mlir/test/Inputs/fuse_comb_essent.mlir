// Two four-op cones read the same ports: signature keeps one comb, while
// ESSENT MFFCs split into two partitions unless the cutoff merges them.
module attributes {pyc.top = @Essent, pyc.frontend.contract = "pycircuit"} {
  func.func @Essent(%clk : !pyc.clock, %rst : !pyc.reset, %a : i1, %b : i1)
      -> (i1, i1)
      attributes {arg_names = ["clk", "rst", "a", "b"], result_names = ["x", "y"], pyc.kind = "module", pyc.inline = "false", pyc.params = "{}", pyc.base = "Essent", pyc.struct.metrics = "{\"ast_node_count\":0,\"collection_count\":0,\"collection_instance_count\":0,\"estimated_inline_cost\":0,\"hardware_call_count\":0,\"instance_count\":0,\"loop_count\":0,\"module_call_count\":0,\"module_family_collection_count\":0,\"repeat_pressure\":0,\"repeated_body_clusters\":[],\"source_loc\":0,\"state_alloc_count\":0,\"state_call_count\":0}", pyc.struct.collections = "[]", pyc.value_params = [], pyc.value_param_types = []} {
    %x0 = pyc.not %a : i1
    %x1 = pyc.and %x0, %b : i1, i1 -> i1
    %x2 = pyc.or %x1, %a : i1, i1 -> i1
    %x3 = pyc.not %x2 : i1
    %y0 = pyc.not %b : i1
    %y1 = pyc.or %y0, %a : i1, i1 -> i1
    %y2 = pyc.and %y1, %b : i1, i1 -> i1
    %y3 = pyc.not %y2 : i1
    return %x3, %y3 : i1, i1
  }
}

