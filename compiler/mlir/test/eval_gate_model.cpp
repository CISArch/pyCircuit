// Eval-gate driver: the gated model must track a software model.
#include MODEL_HEADER

#include <cassert>
#include <cstdint>

namespace {

// c1 = a + b, then 15 stages alternating xor a / add b.
std::uint8_t chain(std::uint8_t a, std::uint8_t b) {
  std::uint8_t x = static_cast<std::uint8_t>(a + b);
  for (int k = 1; k < 16; ++k)
    x = (k & 1) ? static_cast<std::uint8_t>(x ^ a) : static_cast<std::uint8_t>(x + b);
  return x;
}

} // namespace

int main() {
  pyc::gen::eval_gate_model dut;
  dut.rst = pyc::cpp::Wire<1>(1);
  dut.a = pyc::cpp::Wire<8>(0);
  dut.b = pyc::cpp::Wire<8>(0);
  dut.d = pyc::cpp::Wire<8>(0);

  auto step = [&]() { dut.step(); };
  // state takes chain(a, b) at the edge and sum = state + chain(a, b).
  auto expect = [&](std::uint8_t next) {
    assert(dut.state.value() == next);
    assert(dut.sum.value() == static_cast<std::uint8_t>(next + next));
  };

  for (int i = 0; i < 4; ++i)
    step();
  dut.rst = pyc::cpp::Wire<1>(0);

  for (int i = 0; i < 2000; ++i) {
    const auto a = static_cast<std::uint8_t>(i * 37 + 11);
    const auto b = static_cast<std::uint8_t>(i * 97 + 3);
    dut.a = pyc::cpp::Wire<8>(a);
    dut.b = pyc::cpp::Wire<8>(b);
    step();
    expect(chain(a, b));
  }

  std::uint8_t history[4] = {};
  for (int i = 0; i < 64; ++i) {
    const auto d = static_cast<std::uint8_t>((i / 6) * 17 + 3);
    dut.d = pyc::cpp::Wire<8>(d);
    step();
    for (int k = 3; k > 0; --k)
      history[k] = history[k - 1];
    history[0] = d;
    assert(dut.tap.value() == history[2]);
    assert(dut.tap_plus.value() == static_cast<std::uint8_t>(history[1] + 5));
    assert(dut.tail.value() == history[3]);
  }
}
