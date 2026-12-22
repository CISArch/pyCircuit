module attributes {pyc.frontend.contract = "pycircuit", pyc.top = @comb_bitmask_wake} {
  func.func @comb_bitmask_wake(%lo: i4, %hi: i4, %x: i8, %y: i8, %z: i8, %sel: i1, %w: i4, %a32: i32, %b32: i32, %z64: i64, %wlo: i40, %whi: i40) -> (i8, i8, i8, i8, i8, i8, i8, i8, i8, i8, i64, i8, i8) attributes {arg_names = ["lo", "hi", "x", "y", "z", "sel", "w", "a32", "b32", "z64", "wlo", "whi"], pyc.base = "comb_bitmask_wake", pyc.inline = "false", pyc.kind = "module", pyc.params = "{}", pyc.struct.collections = "[]", pyc.struct.metrics = "{\22ast_node_count\22:0,\22collection_count\22:0,\22collection_instance_count\22:0,\22estimated_inline_cost\22:0,\22hardware_call_count\22:0,\22instance_count\22:0,\22loop_count\22:0,\22module_call_count\22:0,\22module_family_collection_count\22:0,\22repeat_pressure\22:0,\22repeated_body_clusters\22:[],\22source_loc\22:0,\22state_alloc_count\22:0,\22state_call_count\22:0}", pyc.value_param_types = [], pyc.value_params = [], result_names = ["out_low", "out_high", "out_full", "out_bit0", "out_add", "out_mixed", "out_trunc", "out_shift", "out_prio", "out64_low", "out64_full", "out80_low", "out80_high"]} {
    %p = pyc.comb(%lo, %hi) : (i4, i4) -> i8 {
    ^bb0(%a: i4, %b: i4):
      %c = pyc.concat(%b, %a) : (i4, i4) -> i8
      pyc.yield %c : i8
    }
    %out_low = pyc.comb(%p, %x) : (i8, i8) -> i8 {
    ^bb0(%pp: i8, %xx: i8):
      %e = pyc.extract %pp {lsb = 0 : i64, msb = 3 : i64} : i8 -> i4
      %ze = pyc.zext %e : i4 -> i8
      %v = pyc.xor %ze, %xx : i8, i8 -> i8
      %k = pyc.constant 165 : i8
      %r = pyc.xor %v, %k : i8, i8 -> i8
      pyc.yield %r : i8
    }
    %out_high = pyc.comb(%p, %y) : (i8, i8) -> i8 {
    ^bb0(%pp: i8, %yy: i8):
      %e = pyc.extract %pp {lsb = 4 : i64, msb = 7 : i64} : i8 -> i4
      %ze = pyc.zext %e : i4 -> i8
      %v = pyc.xor %ze, %yy : i8, i8 -> i8
      %k = pyc.constant 60 : i8
      %r = pyc.xor %v, %k : i8, i8 -> i8
      pyc.yield %r : i8
    }
    %out_full = pyc.comb(%p, %z) : (i8, i8) -> i8 {
    ^bb0(%pp: i8, %zz: i8):
      %v = pyc.xor %pp, %zz : i8, i8 -> i8
      %k = pyc.constant 119 : i8
      %r = pyc.xor %v, %k : i8, i8 -> i8
      pyc.yield %r : i8
    }
    %out_bit0 = pyc.comb(%p, %x) : (i8, i8) -> i8 {
    ^bb0(%pp: i8, %xx: i8):
      %e = pyc.extract %pp {lsb = 0 : i64, msb = 0 : i64} : i8 -> i1
      %ze = pyc.zext %e : i1 -> i8
      %v = pyc.xor %ze, %xx : i8, i8 -> i8
      %k = pyc.constant 17 : i8
      %r = pyc.xor %v, %k : i8, i8 -> i8
      pyc.yield %r : i8
    }
    %out_add = pyc.comb(%p, %x) : (i8, i8) -> i8 {
    ^bb0(%pp: i8, %xx: i8):
      %a = pyc.add %pp, %xx : i8, i8 -> i8
      %e = pyc.extract %a {lsb = 0 : i64, msb = 3 : i64} : i8 -> i4
      %ze = pyc.zext %e : i4 -> i8
      %k = pyc.constant 102 : i8
      %r = pyc.xor %ze, %k : i8, i8 -> i8
      pyc.yield %r : i8
    }
    %out_mixed = pyc.comb(%p) : (i8) -> i8 {
    ^bb0(%pp: i8):
      %e = pyc.extract %pp {lsb = 0 : i64, msb = 3 : i64} : i8 -> i4
      %ze = pyc.zext %e : i4 -> i8
      %v = pyc.xor %ze, %pp : i8, i8 -> i8
      %k = pyc.constant 85 : i8
      %r = pyc.xor %v, %k : i8, i8 -> i8
      pyc.yield %r : i8
    }
    %out_trunc = pyc.comb(%p, %w) : (i8, i4) -> i8 {
    ^bb0(%pp: i8, %ww: i4):
      %t = pyc.trunc %pp : i8 -> i4
      %c = pyc.concat(%ww, %t) : (i4, i4) -> i8
      %k = pyc.constant 171 : i8
      %r = pyc.xor %c, %k : i8, i8 -> i8
      pyc.yield %r : i8
    }
    %out_shift = pyc.comb(%p) : (i8) -> i8 {
    ^bb0(%pp: i8):
      %s = pyc.shli %pp {amount = 4 : i64} : i8
      %e = pyc.extract %s {lsb = 4 : i64, msb = 7 : i64} : i8 -> i4
      %ze = pyc.zext %e : i4 -> i8
      %k = pyc.constant 34 : i8
      %r = pyc.xor %ze, %k : i8, i8 -> i8
      pyc.yield %r : i8
    }
    %out_prio = pyc.comb(%p, %sel) : (i8, i1) -> i8 {
    ^bb0(%pp: i8, %ss: i1):
      %e = pyc.extract %pp {lsb = 0 : i64, msb = 3 : i64} : i8 -> i4
      %k5 = pyc.constant 5 : i4
      %ps = pyc.prio_select %e, [%ss], [%k5] : i4
      %ze = pyc.zext %ps : i4 -> i8
      %k = pyc.constant 51 : i8
      %r = pyc.xor %ze, %k : i8, i8 -> i8
      pyc.yield %r : i8
    }
    %p64 = pyc.comb(%a32, %b32) : (i32, i32) -> i64 {
    ^bb0(%a: i32, %b: i32):
      %c = pyc.concat(%b, %a) : (i32, i32) -> i64
      pyc.yield %c : i64
    }
    %out64_low = pyc.comb(%p64, %x) : (i64, i8) -> i8 {
    ^bb0(%pp: i64, %xx: i8):
      %e = pyc.extract %pp {lsb = 0 : i64, msb = 7 : i64} : i64 -> i8
      %v = pyc.xor %e, %xx : i8, i8 -> i8
      %k = pyc.constant 136 : i8
      %r = pyc.xor %v, %k : i8, i8 -> i8
      pyc.yield %r : i8
    }
    %out64_full = pyc.comb(%p64, %z64) : (i64, i64) -> i64 {
    ^bb0(%pp: i64, %zz: i64):
      %v = pyc.xor %pp, %zz : i64, i64 -> i64
      %k = pyc.constant 1311768467463790320 : i64
      %r = pyc.xor %v, %k : i64, i64 -> i64
      pyc.yield %r : i64
    }
    %p80 = pyc.comb(%wlo, %whi) : (i40, i40) -> i80 {
    ^bb0(%a: i40, %b: i40):
      %c = pyc.concat(%b, %a) : (i40, i40) -> i80
      pyc.yield %c : i80
    }
    %out80_low = pyc.comb(%p80, %x) : (i80, i8) -> i8 {
    ^bb0(%pp: i80, %xx: i8):
      %e = pyc.extract %pp {lsb = 0 : i64, msb = 7 : i64} : i80 -> i8
      %v = pyc.xor %e, %xx : i8, i8 -> i8
      %k = pyc.constant 68 : i8
      %r = pyc.xor %v, %k : i8, i8 -> i8
      pyc.yield %r : i8
    }
    %out80_high = pyc.comb(%p80, %y) : (i80, i8) -> i8 {
    ^bb0(%pp: i80, %yy: i8):
      %e = pyc.extract %pp {lsb = 40 : i64, msb = 47 : i64} : i80 -> i8
      %v = pyc.xor %e, %yy : i8, i8 -> i8
      %k = pyc.constant 112 : i8
      %r = pyc.xor %v, %k : i8, i8 -> i8
      pyc.yield %r : i8
    }
    return %out_low, %out_high, %out_full, %out_bit0, %out_add, %out_mixed, %out_trunc, %out_shift, %out_prio, %out64_low, %out64_full, %out80_low, %out80_high : i8, i8, i8, i8, i8, i8, i8, i8, i8, i8, i64, i8, i8
  }
}
