#pragma once

#include <cstdint>

#include "pyc_bits.hpp"
#include "pyc_change_detect.hpp"
#include "pyc_clock.hpp"
#include "pyc_component.hpp"
#include "pyc_connector.hpp"
#include "pyc_reg.hpp"
#include "pyc_delay_line.hpp"
#include "pyc_fifo.hpp"
#include "pyc_cdc_sync.hpp"
#include "pyc_probe_registry.hpp"
#include "pyc_sync_mem.hpp"
#include "pyc_async_mem.hpp"
#include "pyc_async_fifo.hpp"
#include "pyc_ops.hpp"
#include "pyc_primitives.hpp"

namespace pyc::cpp {

// Complete one full clock cycle (pre-edge eval -> rising-edge sample/commit ->
// post-edge eval -> falling-edge bookkeeping) for a pycc-generated C++ model.
// Automatically maintains the 2-phase edge-detection protocol so testbenches
// cannot accidentally stall ClockedElement edge detection after cycle 1.
template <typename Dut>
inline void stepCycle(Dut &dut, Wire<1> &clk) {
  if (clk.toBool()) {
    clk = Wire<1>(0);
    dut.tick_sample();
    dut.tick_commit();
  }
  dut.eval();
  clk = Wire<1>(1);
  dut.tick_sample();
  dut.tick_commit();
  dut.eval();
  clk = Wire<1>(0);
  dut.tick_sample();
  dut.tick_commit();
}

template <typename Dut>
inline void stepCycles(Dut &dut, Wire<1> &clk, std::uint64_t cycles) {
  for (std::uint64_t i = 0; i < cycles; ++i)
    stepCycle(dut, clk);
}

} // namespace pyc::cpp
