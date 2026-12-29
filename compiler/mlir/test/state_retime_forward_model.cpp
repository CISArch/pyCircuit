#include MODEL_HEADER

#include <cstdint>
#include <iostream>

int main() {
  pyc::gen::state_retime_forward_codegen model;
  std::uint32_t seed = 0x12345678u;
  std::uint64_t checksum = 0x9e3779b97f4a7c15ULL;
  constexpr unsigned kCycles = 2048;
  for (unsigned cycle = 0; cycle < kCycles; ++cycle) {
    seed = seed * 1664525u + 1013904223u;
    const bool reset = cycle < 2 || cycle == 331 || cycle == 1024 || cycle == 1531;
    model.rst = pyc::cpp::Wire<1>(reset ? 1 : 0);
    model.en = pyc::cpp::Wire<1>(((seed >> 8) & 7) != 0 ? 1 : 0);
    model.en2 = pyc::cpp::Wire<1>(((seed >> 13) & 3) != 0 ? 1 : 0);
    model.ld = pyc::cpp::Wire<1>(((seed >> 19) & 15) == 0 ? 1 : 0);
    model.x = pyc::cpp::Wire<8>(static_cast<std::uint8_t>(seed >> 3));
    model.y =
        pyc::cpp::Wire<8>(static_cast<std::uint8_t>(seed >> 11) * 3u + 1u);
    model.clk = pyc::cpp::Wire<1>(0);
    model.eval();
    model.tick_sample();
    model.tick_commit();
    model.eval();
    model.clk = pyc::cpp::Wire<1>(1);
    model.eval();
    model.tick_sample();
    model.tick_commit();
    model.eval();

    for (std::uint8_t value :
         {static_cast<std::uint8_t>(model.serial.value()),
          static_cast<std::uint8_t>(model.join.value()),
          static_cast<std::uint8_t>(model.fan.value()),
          static_cast<std::uint8_t>(model.mismatch.value()),
          static_cast<std::uint8_t>(model.cnt.value())})
      checksum = checksum * 0x100000001b3ULL + value + 1u;
  }
  std::cout << "cycles=" << kCycles << " checksum=" << checksum << "\n";
  return 0;
}
