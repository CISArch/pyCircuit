module {
  func.func @f(%clk: !pyc.clock, %rst: !pyc.reset, %in: i8, %en: i1) -> i8 {
    %init = pyc.constant 0 : i8
    // expected-error@+1 {{pyc.reg takes clk, rst, next, init and optionally an enable before next}}
    %q = pyc.reg %clk, %rst, %en, %in, %init, %en : i8
    func.return %q : i8
  }
}
