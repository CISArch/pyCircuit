#include "branchless_poll.cpp"

#include <iostream>

namespace {

using Dut = pyc::gen::branchless_poll;

int fail(const char *message) {
  std::cerr << "branchless poll gate: " << message << "\n";
  return 1;
}

} // namespace

int main() {
  Dut dut;
  dut.a = pyc::cpp::Wire<8>(0x12);
  dut.mask = pyc::cpp::Wire<8>(0xff);
  dut.bias = pyc::cpp::Wire<8>(0x03);
  dut.eval();
  if (dut.child_out.word(0) != 0x12 || dut.mirror.word(0) != 0x11 ||
      dut.result.word(0) != 0x01)
    return fail("first evaluation produced the wrong value");
  if (dut.extra_a.word(0) != 0x12 || dut.extra_b.word(0) != 0x01)
    return fail("published output ports disagree with their sources");

  dut.mask = pyc::cpp::Wire<8>(0);
  dut.eval();
  if (dut.child_out.word(0) != 0 || dut.mirror.word(0) != 0x03 ||
      dut.result.word(0) != 0x03)
    return fail("changed instance output did not republish");

  dut.tick_sample();
  dut.tick_commit();
  dut.eval();
  if (dut.extra_a.word(0) != 0 || dut.extra_b.word(0) != 0x03)
    return fail("tick round trip changed published outputs");

  std::cout << "ok branchless poll semantics\n";
  return 0;
}
