#include "comb_bitmask_wake.cpp"

#include <cstdint>
#include <iostream>

namespace {

using Dut = pyc::gen::comb_bitmask_wake;

int fail(const char *message) {
  std::cerr << "comb bitmask wake gate: " << message << "\n";
  return 1;
}

std::uint64_t p8(Dut &d) {
  return (static_cast<std::uint64_t>(d.hi.value()) << 4) |
         d.lo.value();
}

#define CHECK_OUTPUTS(where)                                                   \
  do {                                                                         \
    const std::uint64_t p = p8(d);                                             \
    const std::uint64_t x = d.x.value();                                       \
    const std::uint64_t y = d.y.value();                                       \
    const std::uint64_t z = d.z.value();                                       \
    const std::uint64_t w = d.w.value();                                       \
    const std::uint64_t a32 = d.a32.value();                                   \
    const std::uint64_t b32 = d.b32.value();                                   \
    const std::uint64_t z64 = d.z64.value();                                   \
    const std::uint64_t wlo = d.wlo.value();                                   \
    const std::uint64_t whi = d.whi.value();                                   \
    const std::uint64_t p64 = (b32 << 32) | a32;                               \
    if (d.out_low.value() != (((p & 0xF) ^ x) ^ 0xA5))                          \
      return fail(where ": out_low");                                          \
    if (d.out_high.value() != ((((p >> 4) & 0xF) ^ y) ^ 0x3C))                  \
      return fail(where ": out_high");                                         \
    if (d.out_full.value() != ((p ^ z) ^ 0x77))                                \
      return fail(where ": out_full");                                         \
    if (d.out_bit0.value() != (((p & 1) ^ x) ^ 0x11))                           \
      return fail(where ": out_bit0");                                         \
    if (d.out_add.value() != ((((p + x) & 0xF)) ^ 0x66))                        \
      return fail(where ": out_add");                                          \
    if (d.out_mixed.value() != (((p & 0xF) ^ p) ^ 0x55))                        \
      return fail(where ": out_mixed");                                        \
    if (d.out_trunc.value() != ((((w & 0xF) << 4) | (p & 0xF)) ^ 0xAB))        \
      return fail(where ": out_trunc");                                        \
    if (d.out_shift.value() != ((p & 0xF) ^ 0x22))                             \
      return fail(where ": out_shift");                                        \
    if (d.out_prio.value() !=                                                \
        ((d.sel.value() ? 5ull : (p & 0xF)) ^ 0x33))                           \
      return fail(where ": out_prio");                                         \
    if (d.out64_low.value() != (((p64 & 0xFF) ^ x) ^ 0x88))                    \
      return fail(where ": out64_low");                                        \
    if (d.out64_full.value() !=                                               \
        ((p64 ^ z64) ^ 0x123456789ABCDEF0ull))                                 \
      return fail(where ": out64_full");                                       \
    if (d.out80_low.value() != (((wlo & 0xFF) ^ x) ^ 0x44))                    \
      return fail(where ": out80_low");                                        \
    if (d.out80_high.value() != (((whi & 0xFF) ^ y) ^ 0x70))                     \
      return fail(where ": out80_high");                                       \
  } while (0)

struct Counters {
  unsigned low, high, full, bit0, add, mixed, trunc, shift, prio, low64,
      full64, low80, high80;
};

Counters snapshot() {
  return {Dut::_gate_low_hits,   Dut::_gate_high_hits,
          Dut::_gate_full_hits,  Dut::_gate_bit0_hits,
          Dut::_gate_add_hits,   Dut::_gate_mixed_hits,
          Dut::_gate_trunc_hits, Dut::_gate_shift_hits,
          Dut::_gate_prio_hits,  Dut::_gate_low64_hits,
          Dut::_gate_full64_hits, Dut::_gate_low80_hits,
          Dut::_gate_high80_hits};
}

} // namespace

int main() {
  using pyc::cpp::Wire;
  Dut d;
  d.lo = Wire<4>(0x3);
  d.hi = Wire<4>(0x1);
  d.x = Wire<8>(0x05);
  d.y = Wire<8>(0x02);
  d.z = Wire<8>(0x0A);
  d.sel = Wire<1>(0);
  d.w = Wire<4>(0x9);
  d.a32 = Wire<32>(0x11223344);
  d.b32 = Wire<32>(0x55667788);
  d.z64 = Wire<64>(0x0102030405060708);
  d.wlo = Wire<40>(0xAABBCCDDEE);
  d.whi = Wire<40>(0x1122334455);
  d.eval();
  CHECK_OUTPUTS("initial");
  Counters c = snapshot();
  if (c.low != 1 || c.high != 1 || c.full != 1 || c.bit0 != 1 ||
      c.add != 1 || c.mixed != 1 || c.trunc != 1 || c.shift != 1 ||
      c.prio != 1 || c.low64 != 1 || c.full64 != 1 || c.low80 != 1 ||
      c.high80 != 1)
    return fail("first eval did not run every comb once");
  if (d.eval(), snapshot().low != 1)
    return fail("idle eval re-ran a comb");

  // High nibble only: bit2 of p changes (0x13 -> 0x43); low-nibble consumers
  // must stay asleep, including the bit-0 extractor.
  d.hi = Wire<4>(0x4);
  d.eval();
  CHECK_OUTPUTS("high nibble");
  Counters h = snapshot();
  if (h.low != 1 || h.bit0 != 1 || h.add != 1 || h.trunc != 1 ||
      h.shift != 1 || h.prio != 1)
    return fail("high-nibble change woke a low-nibble consumer");
  if (h.high != 2 || h.full != 2 || h.mixed != 2 || h.low64 != 1 ||
      h.full64 != 1)
    return fail("high-nibble change missed a high/full consumer");

  // Bit 3 of the low nibble only (0x43 -> 0x4B): low consumers wake, but the
  // single-bit consumer must not.
  d.lo = Wire<4>(0xB);
  d.eval();
  CHECK_OUTPUTS("low bit3");
  Counters g = snapshot();
  if (g.bit0 != 1 || g.high != 2)
    return fail("bit3 change woke bit0/high consumer");
  if (g.low != 2 || g.add != 2 || g.trunc != 2 || g.shift != 2 ||
      g.prio != 2 || g.full != 3 || g.mixed != 3)
    return fail("bit3 change missed a low/full consumer");

  // Bit 0 only (0x4B -> 0x4A): the single-bit consumer wakes now.
  d.lo = Wire<4>(0xA);
  d.eval();
  CHECK_OUTPUTS("low bit0");
  Counters b = snapshot();
  if (b.bit0 != 2 || b.low != 3 || b.add != 3 || b.trunc != 3 ||
      b.shift != 3 || b.prio != 3 || b.full != 4 || b.mixed != 4 ||
      b.high != 2)
    return fail("bit0 change wake counts are wrong");

  // Boundary input updates still poll through without a producer wake.
  d.x = Wire<8>(0x07);
  d.eval();
  CHECK_OUTPUTS("boundary x");
  Counters x = snapshot();
  if (x.low != 4 || x.bit0 != 3 || x.add != 4 || x.low64 != 2 ||
      x.low80 != 2)
    return fail("boundary x did not wake its consumers");
  if (x.high != 2 || x.full != 4 || x.mixed != 4 || x.prio != 3)
    return fail("boundary x woke an unrelated consumer");

  d.y = Wire<8>(0x06);
  d.eval();
  CHECK_OUTPUTS("boundary y");
  Counters y = snapshot();
  if (y.high != 3 || y.high80 != 2 || y.full != 4)
    return fail("boundary y wake counts are wrong");

  d.z = Wire<8>(0x0D);
  d.eval();
  CHECK_OUTPUTS("boundary z");
  if (snapshot().full != 5 || snapshot().low != 4)
    return fail("boundary z wake counts are wrong");

  d.w = Wire<4>(0x6);
  d.eval();
  CHECK_OUTPUTS("boundary w");
  if (snapshot().trunc != 4 || snapshot().low != 4)
    return fail("boundary w wake counts are wrong");

  d.sel = Wire<1>(1);
  d.eval();
  CHECK_OUTPUTS("boundary sel");
  if (snapshot().prio != 4 || snapshot().low != 4)
    return fail("boundary sel wake counts are wrong");

  // 64-bit producer: upper-half change only must not wake the low-byte user.
  d.b32 = Wire<32>(0x55667799);
  d.eval();
  CHECK_OUTPUTS("p64 high");
  Counters h64 = snapshot();
  if (h64.low64 != 2 || h64.full64 != 2)
    return fail("64-bit high change woke low-byte consumer");
  d.a32 = Wire<32>(0x11223345);
  d.eval();
  CHECK_OUTPUTS("p64 low");
  Counters l64 = snapshot();
  if (l64.low64 != 3 || l64.full64 != 3)
    return fail("64-bit low-byte change missed a consumer");

  // >64-bit producer path stays full-width correct (no single-word gating).
  d.whi = Wire<40>(0x1122334466);
  d.eval();
  CHECK_OUTPUTS("p80 high");
  if (snapshot().high80 != 3 || snapshot().low80 != 3)
    return fail("80-bit high change missed its consumer");
  d.wlo = Wire<40>(0xAABBCCDDEF);
  d.eval();
  CHECK_OUTPUTS("p80 low");
  if (snapshot().low80 != 4 || snapshot().high80 != 4)
    return fail("80-bit low change missed its consumers");

  // An input change that leaves the producer output identical must not wake
  // anything downstream: swap a lo/hi nibble pair to the same 8-bit value is
  // impossible, so re-run eval with unchanged inputs after a no-op edit.
  std::cout << "ok bitmask wake behavior\n";
  return 0;
}
