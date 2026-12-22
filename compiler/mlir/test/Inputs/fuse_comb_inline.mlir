module attributes {pyc.frontend.contract = "pycircuit", pyc.top = @fuse_comb_inline} {
  func.func @fuse_comb_inline(%arg0: i1, %arg1: i1, %arg2: i256, %arg3: i256,
                             %arg4: i256, %arg5: i256, %arg6: i256,
                             %arg7: i256) -> (i256, i256)
      attributes {arg_names = ["a", "b", "p", "q", "e", "f", "g", "h"],
                  pyc.base = "fuse_comb_inline", pyc.inline = "false",
                  pyc.kind = "module", pyc.params = "{}",
                  pyc.struct.collections = "[]",
                  pyc.struct.metrics = "{\"ast_node_count\":0,\"collection_count\":0,\"collection_instance_count\":0,\"estimated_inline_cost\":0,\"hardware_call_count\":0,\"instance_count\":0,\"loop_count\":0,\"module_call_count\":0,\"module_family_collection_count\":0,\"repeat_pressure\":0,\"repeated_body_clusters\":[],\"source_loc\":0,\"state_alloc_count\":0,\"state_call_count\":0}",
                  result_names = ["c1", "c2"]} {
    // Small shared expression (%x) feeds both consumer groups; the wide
    // shared cone (%w0..%w2) feeds the same groups and costs more to copy.
    %x = pyc.and %arg0, %arg1 : i1, i1 -> i1
    %three = pyc.constant 3 : i256
    %w0 = pyc.add %arg2, %arg3 : i256, i256 -> i256
    %w1 = pyc.mul %w0, %three : i256, i256 -> i256
    %w2 = pyc.xor %w1, %w0 : i256, i256 -> i256
    %y1 = pyc.xor %arg4, %arg5 : i256, i256 -> i256
    %y2 = pyc.or %arg6, %arg7 : i256, i256 -> i256
    %c1 = pyc.mux %x, %y1, %w2 : i1, i256, i256 -> i256
    %c2 = pyc.mux %x, %w2, %y2 : i1, i256, i256 -> i256
    return %c1, %c2 : i256, i256
  }
}
