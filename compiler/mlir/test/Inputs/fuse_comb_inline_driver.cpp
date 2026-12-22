#include "fuse_comb_inline.cpp"

#include <cstdint>
#include <iostream>

namespace {

using Dut = pyc::gen::fuse_comb_inline;
using W = pyc::cpp::Wire<256>;

W word256(std::uint64_t lo) { return W({lo, 0, 0, 0}); }

void setInputs(Dut &dut, bool a, bool b, std::uint64_t p, std::uint64_t q,
               std::uint64_t e, std::uint64_t f, std::uint64_t g,
               std::uint64_t h) {
  dut.a = pyc::cpp::Wire<1>(a ? 1u : 0u);
  dut.b = pyc::cpp::Wire<1>(b ? 1u : 0u);
  dut.p = word256(p);
  dut.q = word256(q);
  dut.e = word256(e);
  dut.f = word256(f);
  dut.g = word256(g);
  dut.h = word256(h);
}

int check(const Dut &dut, const char *label) {
  const bool x = dut.a.toBool() && dut.b.toBool();
  const W w0 = dut.p + dut.q;
  const W w2 = (w0 * word256(3)) ^ w0;
  const W y1 = dut.e ^ dut.f;
  const W y2 = dut.g | dut.h;
  const W want1 = x ? y1 : w2;
  const W want2 = x ? w2 : y2;
  if (dut.c1 != want1 || dut.c2 != want2) {
    std::cerr << "fuse comb inline gate: mismatch at " << label << "\n";
    return 1;
  }
  return 0;
}

} // namespace

int main() {
  Dut dut;
  setInputs(dut, true, true, 5, 7, 0xdead, 0xbeef, 0x1234, 0x5678);
  dut.eval();
  if (check(dut, "first")) return 1;
  dut.eval();
  if (check(dut, "stable")) return 1;

  setInputs(dut, true, false, 5, 7, 0xdead, 0xbeef, 0x1234, 0x5678);
  dut.eval();
  if (check(dut, "select toggles")) return 1;

  setInputs(dut, true, true, 0x10, 0x20, 0x777, 0x888, 0x1234, 0x5678);
  dut.eval();
  if (check(dut, "wide change under select")) return 1;

  setInputs(dut, true, false, 0x10, 0x20, 0x777, 0x888, 0x9, 0xa);
  dut.eval();
  if (check(dut, "other path after toggle")) return 1;

  std::cout << "ok fuse_comb_inline\n";
  return 0;
}
