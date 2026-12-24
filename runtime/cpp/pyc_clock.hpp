#pragma once

namespace pyc::cpp {

struct ClockDomain {
  bool clk = false;
  bool rst = false;
};

// Cycle-accurate mode switch, shared by every state loop and every clocked
// component in the model. A model emitted with `pycc --cpp-step-api` sets it
// once in its constructor: step() then issues exactly one rising edge per
// period and never a falling edge, so the stored clock level each object keeps
// for edge detection is not needed. While it is set, "clock is high" is the
// edge. Off by default, so an edge-driven model is unchanged.
//
// One model-wide flag rather than a per-object setter: loops, delay loops and
// memories are registered through several different paths (fused table, phased
// members, inline memory members), and the emitter would have to enumerate
// all of them to flip each one.
inline bool &pycStepModeFlag() {
  static thread_local bool enabled = false;
  return enabled;
}
inline bool pycStepModeEnabled() { return pycStepModeFlag(); }
inline void pycSetStepMode(bool on) {
  pycStepModeFlag() = on;
}

} // namespace pyc::cpp
