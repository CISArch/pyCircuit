module {
  func.func @reg_no_enable(%clk: !pyc.clock, %rst: !pyc.reset, %in: i8) -> i8 {
    %init = pyc.constant 0 : i8
    %q = pyc.reg %clk, %rst, %in, %init : i8
    func.return %q : i8
  }

  func.func @reg_with_enable(%clk: !pyc.clock, %rst: !pyc.reset, %in: i8, %en: i1) -> i8 {
    %init = pyc.constant 0 : i8
    %q = pyc.reg %clk, %rst, %en, %in, %init : i8
    func.return %q : i8
  }

  func.func @reg_i1_with_enable(%clk: !pyc.clock, %rst: !pyc.reset, %in: i1, %en: i1) -> i1 {
    %init = pyc.constant 0 : i1
    %q = pyc.reg %clk, %rst, %en, %in, %init : i1
    func.return %q : i1
  }

}
