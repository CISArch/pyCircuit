module {
  // expected-note@+1 {{prior use here}}
  func.func @f(%clk: !pyc.clock, %rst: !pyc.reset, %in: i8, %en: i8) -> i8 {
    %init = pyc.constant 0 : i8
    // expected-error@+1 {{use of value '%en' expects different type than prior uses}}
    %q = pyc.reg %clk, %rst, %en, %in, %init : i8
    func.return %q : i8
  }
}
