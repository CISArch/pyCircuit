// Direct-load bench driver for the generated TestHarness model with op-probe hooks.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <chrono>
#include <vector>

#include "TestHarness.hpp"
#include "op_probe.hpp"

namespace {

using pyc::gen::TestHarness;
using Lane = pyc::cpp::pycSyncMemNM<25, 8, 33554432, 1, 1, true>;

constexpr unsigned long long kBase = 0x80000000ull;
constexpr unsigned long long kHaltOk = 0x80007F00ull;
constexpr unsigned long long kHaltFail = 0x80007E00ull;
constexpr unsigned long long kMmioBase = 0x60000000ull;
constexpr unsigned long long kVerdictOff = 0x100ull;

Lane *g_lanes[8] = {};
pyc::cpp::pycSyncMemNM<9, 8, 512, 1, 1, true> *g_mmio[8] = {};

Lane *lane_of(unsigned long long off) { return g_lanes[7 - (off & 7u)]; }
unsigned char peek8(unsigned long long off) {
  return static_cast<unsigned char>(lane_of(off)->peekEntry(off >> 3));
}
void poke8(unsigned long long off, unsigned char v) {
  lane_of(off)->pokeEntry(off >> 3, v);
}
void poke32(unsigned long long off, unsigned v) {
  for (int i = 0; i < 4; ++i) poke8(off + i, (v >> (8 * i)) & 0xffu);
}
unsigned peek32(unsigned long long off) {
  unsigned v = 0;
  for (int i = 3; i >= 0; --i) v = (v << 8) | peek8(off + i);
  return v;
}

bool load_image(const char *path, std::vector<unsigned char> &bytes) {
  FILE *f = std::fopen(path, "rb");
  if (!f) return false;
  std::fseek(f, 0, SEEK_END);
  long n = std::ftell(f);
  std::fseek(f, 0, SEEK_SET);
  if (n <= 0) { std::fclose(f); return false; }
  bytes.resize(static_cast<size_t>(n));
  size_t got = std::fread(bytes.data(), 1, bytes.size(), f);
  std::fclose(f);
  return got == bytes.size();
}

// lui t0,0x60000 ; addi t0,t0,0x100 ; addi t1,zero,S ; sw t1,0(t0) ; j .
void install_verdict_stub(unsigned long long addr, unsigned sentinel) {
  const unsigned code[5] = {0x600002b7u, 0x10028293u,
                            sentinel == 1 ? 0x00100313u : 0x00200313u,
                            0x0062a023u, 0x0000006fu};
  for (int i = 0; i < 5; ++i) poke32(addr - kBase + 4 * i, code[i]);
}

}  // namespace

int main(int argc, char **argv) {
  const char *img = argc > 1 ? argv[1] : "bench.img";
  long max_cycles = argc > 2 ? std::atol(argv[2]) : 4000000L;
  const char *case_name = argc > 3 ? argv[3] : "bench";
  auto t_start = std::chrono::steady_clock::now();

  std::vector<unsigned char> bytes;
  if (!load_image(img, bytes)) {
    std::printf("no image: %s\n", img);
    return 2;
  }

  TestHarness dut;
  Lane *ls[8] = {
      dut.AXI4RAM_rst_i1_mem_1, dut.AXI4RAM_rst_i1_mem_2,
      dut.AXI4RAM_rst_i1_mem_3, dut.AXI4RAM_rst_i1_mem_4,
      dut.AXI4RAM_rst_i1_mem_5, dut.AXI4RAM_rst_i1_mem_6,
      dut.AXI4RAM_rst_i1_mem_7, dut.AXI4RAM_rst_i1_mem_8,
  };
  pyc::cpp::pycSyncMemNM<9, 8, 512, 1, 1, true> *ms[8] = {
      dut.AXI4RAM_1_rst_i1_mem_1, dut.AXI4RAM_1_rst_i1_mem_2,
      dut.AXI4RAM_1_rst_i1_mem_3, dut.AXI4RAM_1_rst_i1_mem_4,
      dut.AXI4RAM_1_rst_i1_mem_5, dut.AXI4RAM_1_rst_i1_mem_6,
      dut.AXI4RAM_1_rst_i1_mem_7, dut.AXI4RAM_1_rst_i1_mem_8,
  };
  for (int i = 0; i < 8; ++i) {
    if (!ls[i] || !ms[i]) { std::fprintf(stderr, "null memory lane %d\n", i + 1); return 2; }
    g_lanes[i] = ls[i];
    g_mmio[i] = ms[i];
  }
  for (size_t i = 0; i < bytes.size(); ++i) poke8(i, bytes[i]);
  install_verdict_stub(kHaltOk, 1);
  install_verdict_stub(kHaltFail, 2);
  pyc_op_probe::init(std::getenv("PYC_OP_CYCLES"), std::getenv("PYC_OP_OUT"));
  pyc_op_probe::set_cycle(-1);

  auto posedge = [&] {
    dut.eval();
    dut.clock = pyc::cpp::Wire<1>(1);
    dut.pyc_clk = pyc::cpp::Wire<1>(1);
    dut.tick_sample();
    dut.tick_commit();
    dut.eval();
  };
  auto negedge = [&] {
    dut.clock = pyc::cpp::Wire<1>(0);
    dut.pyc_clk = pyc::cpp::Wire<1>(0);
    dut.tick_sample();
    dut.tick_commit();
    dut.eval();
  };

  dut.clock = pyc::cpp::Wire<1>(0);
  dut.pyc_clk = pyc::cpp::Wire<1>(0);
  dut.reset = pyc::cpp::Wire<1>(1);
  dut.pyc_rst = pyc::cpp::Wire<1>(1);
  for (int i = 0; i < 16; ++i) { posedge(); negedge(); }
  dut.reset = pyc::cpp::Wire<1>(0);
  dut.pyc_rst = pyc::cpp::Wire<1>(0);

  long cycles = 0;
  int verdict_word = 0;
  for (; cycles < max_cycles; ++cycles) {
    pyc_op_probe::set_cycle(cycles);
    posedge();
    unsigned long long voff = kVerdictOff;
    unsigned w = 0;
    for (int i = 3; i >= 0; --i)
      w = (w << 8) | static_cast<unsigned char>(g_mmio[7 - ((voff + i) & 7u)]->peekEntry((voff + i) >> 3));
    verdict_word = static_cast<int>(w);
    if (verdict_word == 1 || verdict_word == 2) { pyc_op_probe::cycle_end(cycles); break; }
    negedge();
    pyc_op_probe::cycle_end(cycles);
  }
  pyc_op_probe::finish();
  double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t_start).count();
  const bool completed = verdict_word == 1 || verdict_word == 2;
  const bool pass = verdict_word == 1;
  const char *verdict = pass ? "halt_ok" : verdict_word == 2 ? "halt_fail" : "max_cycles";
  std::printf("image %zu bytes, cycles=%ld verdict=%s sentinel=%d\n", bytes.size(), cycles, verdict, verdict_word);
  std::printf("RESULT {\"case\":\"%s\",\"cycles\":%ld,\"verdict\":\"%s\",\"seconds\":%.3f}\n",
              case_name, cycles, verdict, seconds);
  return pass ? 0 : completed ? 1 : 3;
}
