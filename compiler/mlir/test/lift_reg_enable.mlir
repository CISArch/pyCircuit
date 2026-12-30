module {
  func.func @lift(%clk: !pyc.clock, %rst: !pyc.reset, %en: i1, %d: i8, %x: i8) -> (i8, i8, i8) {
    %c0 = pyc.constant 0 : i8
    %w0 = pyc.wire : i8
    %hold_false = pyc.reg %clk, %rst, %w0, %c0 : i8
    %m0 = pyc.mux %en, %d, %hold_false : i1, i8, i8 -> i8
    pyc.assign %w0, %m0 : i8
    %w1 = pyc.wire : i8
    %hold_true = pyc.reg %clk, %rst, %w1, %c0 : i8
    %m1 = pyc.mux %en, %hold_true, %d : i1, i8, i8 -> i8
    pyc.assign %w1, %m1 : i8
    %w2 = pyc.wire : i8
    %plain = pyc.reg %clk, %rst, %w2, %c0 : i8
    %m2 = pyc.mux %en, %d, %x : i1, i8, i8 -> i8
    pyc.assign %w2, %m2 : i8
    func.return %hold_false, %hold_true, %plain : i8, i8, i8
  }
}
