module {
  func.func @state_free(%clk: !pyc.clock, %rst: !pyc.reset, %en: i1, %d: i8) -> (i8, i8, i8) {
    %c0 = pyc.constant 0 : i8
    %wf = pyc.wire : i8
    %free = pyc.reg %clk, %rst, %wf, %c0 : i8
    pyc.assign %wf, %d : i8
    %wa = pyc.wire : i8
    %chain_a = pyc.reg %clk, %rst, %wa, %c0 : i8
    pyc.assign %wa, %d : i8
    %wb = pyc.wire : i8
    %chain_b = pyc.reg %clk, %rst, %wb, %c0 : i8
    %b_next = pyc.add %chain_a, %d : i8, i8 -> i8
    pyc.assign %wb, %b_next : i8
    %ws = pyc.wire : i8
    %self = pyc.reg %clk, %rst, %ws, %c0 : i8
    %s_next = pyc.mux %en, %d, %self : i1, i8, i8 -> i8
    pyc.assign %ws, %s_next : i8
    %wd = pyc.wire : i8
    %to_delay = pyc.reg %clk, %rst, %wd, %c0 : i8
    pyc.assign %wd, %d : i8
    %dl_in = pyc.wire : i8
    %dl = pyc.delay_line %clk, %rst, %dl_in, %c0 {depth = 2 : i64} : i8
    pyc.assign %dl_in, %to_delay : i8
    func.return %free, %chain_b, %self : i8, i8, i8
  }
}
