// A flattened module whose state ops lost `pyc.origin` must fail the gate.
module attributes {pyc.flatten.origins = ["child"]} {
  func.func @top(%clk: !pyc.clock, %rst: !pyc.reset, %en: i1, %in: i8) -> i8 {
    %init = pyc.constant 0 : i8
    // expected-error @+1 {{[PYC994] state op takes part in loop grouping but lost `pyc.origin` after flattening}}
    %q = pyc.reg %clk, %rst, %en, %in, %init : i8
    func.return %q : i8
  }
}
