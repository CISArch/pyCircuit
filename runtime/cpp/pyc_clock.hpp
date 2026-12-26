#pragma once

#include "pyc_bits.hpp"

namespace pyc::cpp {

struct ClockDomain {
  bool clk = false;
  bool rst = false;
};

inline Wire<1> pycNoClock{};

struct ChildAccess {
  template <typename T> static void eval(T &child) { child.eval(); }
};

} // namespace pyc::cpp
