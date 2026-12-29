module attributes {pyc.top = @state_retime_forward_codegen,
                    pyc.frontend.contract = "pycircuit"} {
  func.func @state_retime_forward_codegen(
      %clk: !pyc.clock, %rst: !pyc.reset, %en: i1, %en2: i1,
      %x: i8, %y: i8, %ld: i1)
      -> (i8, i8, i8, i8, i8)
      attributes {arg_names = ["clk", "rst", "en", "en2", "x", "y", "ld"],
                  result_names = ["serial", "join", "fan", "mismatch", "cnt"],
                  pyc.kind = "module", pyc.inline = "false", pyc.params = "{}",
                  pyc.base = "state_retime_forward_codegen",
                  pyc.struct.metrics = "{\22ast_node_count\22:0,\22collection_count\22:0,\22collection_instance_count\22:0,\22estimated_inline_cost\22:0,\22hardware_call_count\22:0,\22instance_count\22:0,\22loop_count\22:0,\22module_call_count\22:0,\22module_family_collection_count\22:0,\22repeat_pressure\22:0,\22repeated_body_clusters\22:[],\22source_loc\22:0,\22state_alloc_count\22:0,\22state_call_count\22:0}",
                  pyc.struct.collections = "[]", pyc.value_params = [],
                  pyc.value_param_types = []} {
    %zero = pyc.constant 0 : i8
    %one = pyc.constant 1 : i8
    %two = pyc.constant 2 : i8
    %c16 = pyc.constant 16 : i8
    %c60 = pyc.constant 60 : i8
    %one4 = pyc.constant 1 : i4
    %f = pyc.add %x, %one : i8, i8 -> i8
    %q = pyc.reg %clk, %rst, %en, %f, %zero : i8
    %g1 = pyc.xor %q, %c16 : i8, i8 -> i8
    %serial = pyc.add %g1, %two : i8, i8 -> i8
    %qa = pyc.reg %clk, %rst, %en, %x, %one : i8
    %qb = pyc.reg %clk, %rst, %en, %y, %two : i8
    %ga = pyc.xor %qa, %c60 : i8, i8 -> i8
    %gb = pyc.add %qb, %two : i8, i8 -> i8
    %join = pyc.and %ga, %gb : i8, i8 -> i8
    %fan = pyc.xor %qa, %one : i8, i8 -> i8
    %qc = pyc.reg %clk, %rst, %en, %x, %zero : i8
    %qd = pyc.reg %clk, %rst, %en2, %y, %zero : i8
    %mismatch = pyc.add %qc, %qd : i8, i8 -> i8
    %cntw = pyc.wire : i8
    %cnt = pyc.reg %clk, %rst, %en, %cntw, %zero : i8
    %low = pyc.extract %cnt {lsb = 0 : i64, msb = 3 : i64} : i8 -> i4
    %inc = pyc.add %low, %one4 : i4, i4 -> i4
    %ext = pyc.zext %inc : i4 -> i8
    %load = pyc.mux %ld, %x, %ext : i1, i8, i8 -> i8
    pyc.assign %cntw, %load : i8
    func.return %serial, %join, %fan, %mismatch, %cnt : i8, i8, i8, i8, i8
  }
}
