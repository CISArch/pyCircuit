module {
  func.func @f(%clk: !pyc.clock, %rst: !pyc.reset, %in: i8) -> i8 {
    // expected-error@+1 {{pyc.reg takes clk, rst, next, init and optionally an enable before next}}
    %q = pyc.reg %clk, %rst, %in : i8
    func.return %q : i8
  }
}
