module attributes {pyc.top = @branchless_poll, pyc.frontend.contract = "pycircuit"} {
func.func @branchless_child(%a: i8, %mask: i8) -> i8 attributes {arg_names = ["a", "mask"], result_names = ["out"], pyc.base = "branchless_child", pyc.params = "{}", pyc.kind = "module", pyc.inline = "false", pyc.value_params = [], pyc.value_param_types = [], pyc.struct.metrics = "{\"ast_node_count\":16,\"collection_count\":0,\"collection_instance_count\":0,\"estimated_inline_cost\":5,\"hardware_call_count\":0,\"instance_count\":0,\"loop_count\":0,\"module_call_count\":0,\"module_family_collection_count\":0,\"repeat_pressure\":0,\"repeated_body_clusters\":[],\"source_loc\":3,\"state_alloc_count\":0,\"state_call_count\":0}", pyc.struct.collections = "[]"} {
  %v1 = pyc.and %a, %mask : i8, i8 -> i8
  func.return %v1 : i8
}

func.func @branchless_poll(%a: i8, %mask: i8, %bias: i8) -> (i8, i8, i8, i8, i8) attributes {arg_names = ["a", "mask", "bias"], result_names = ["child_out", "result", "mirror", "extra_a", "extra_b"], pyc.base = "branchless_poll", pyc.params = "{}", pyc.kind = "module", pyc.inline = "false", pyc.value_params = [], pyc.value_param_types = [], pyc.struct.metrics = "{\"ast_node_count\":84,\"collection_count\":0,\"collection_instance_count\":0,\"estimated_inline_cost\":106,\"hardware_call_count\":6,\"instance_count\":1,\"loop_count\":0,\"module_call_count\":1,\"module_family_collection_count\":0,\"repeat_pressure\":0,\"repeated_body_clusters\":[],\"source_loc\":8,\"state_alloc_count\":0,\"state_call_count\":0}", pyc.struct.collections = "[]"} {
  %v1 = pyc.alias %a {pyc.name = "a__branchless_poll__L13"} : i8
  %v2 = pyc.alias %mask {pyc.name = "mask__branchless_poll__L14"} : i8
  %v3 = pyc.alias %bias {pyc.name = "bias__branchless_poll__L15"} : i8
  %v4 = pyc.instance %v1, %v2 {callee = @branchless_child, name = "u_child"} : (i8, i8) -> i8
  %v5 = pyc.alias %v4 {pyc.name = "child_out__branchless_poll__L16"} : i8
  %v6 = pyc.xor %v5, %v3 : i8, i8 -> i8
  %v7 = pyc.and %v6, %v3 : i8, i8 -> i8
  %v8 = pyc.alias %v5 {pyc.name = "extra_a__branchless_poll__L20"} : i8
  %v9 = pyc.alias %v7 {pyc.name = "extra_b__branchless_poll__L21"} : i8
  func.return %v5, %v7, %v6, %v8, %v9 : i8, i8, i8, i8, i8
}

}
