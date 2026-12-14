#include "fifo_loopback.cpp"

#include <cstdint>
#include <cstdio>

// A FIFO advances on a clock toggle; a repeated eval() at the same clock level
// is steady and must not advance it.
int main() {
  pyc::gen::fifo_loopback dut;
  dut.clk = pyc::cpp::Wire<1>(0);
  dut.rst = pyc::cpp::Wire<1>(1);
  dut.in_valid = pyc::cpp::Wire<1>(0);
  dut.in_data = pyc::cpp::Wire<8>(0);
  dut.out_ready = pyc::cpp::Wire<1>(0);
  dut.eval();
  dut.clk = pyc::cpp::Wire<1>(1);
  dut.eval();

  dut.rst = pyc::cpp::Wire<1>(0);
  dut.in_valid = pyc::cpp::Wire<1>(1);
  dut.in_data = pyc::cpp::Wire<8>(0xAA);
  dut.clk = pyc::cpp::Wire<1>(0);
  dut.eval();
  const unsigned after_change = dut.pyc_fifo_1_inst.debug_count();

  dut.eval();
  const unsigned after_repeat = dut.pyc_fifo_1_inst.debug_count();

  if (after_change != 1 || after_repeat != after_change) {
    std::printf("FIFO_ADVANCED after_change=%u after_repeat=%u\n", after_change,
                after_repeat);
    return 1;
  }
  std::printf("fifo_count=%u after_repeat=%u\n", after_change, after_repeat);
  return 0;
}
