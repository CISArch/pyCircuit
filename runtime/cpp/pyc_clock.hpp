#pragma once

#include "pyc_bits.hpp"

namespace pyc::cpp {

struct ClockDomain {
  bool clk = false;
  bool rst = false;
};

// Cycle-combine models have no clock wire. Their state elements are still
// the same classes as an edge-driven model's -- a ClockedElement holds a
// Wire<1>& and its constructors take one -- but in this mode nothing ever
// reads that reference: the model calls step() on each element, which takes
// the edge as given and never looks at a clock. The emitter binds those
// constructor arguments to this placeholder instead of to a real port, so
// the class interface stays unchanged for the edge-driven path.
inline Wire<1> pycNoClock{};

} // namespace pyc::cpp
