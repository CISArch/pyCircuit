#include "pyc_async_mem.hpp"

#include <cassert>
#include <cstdint>
#include <cstdio>

using namespace pyc::cpp;

template <unsigned AW, unsigned DW, std::size_t Depth>
struct AsyncBench {
  using M = pycAsyncMemNM<AW, DW, Depth, 2, 2>;
  static constexpr unsigned SW = M::StrbWidth;
  Wire<1> clk{0}, ren[2], wv[2];
  Wire<AW> ra[2], wa[2];
  Wire<DW> rd[2], wd[2];
  Wire<SW> st[2];
  const Wire<1> *rens[2] = {&ren[0], &ren[1]};
  const Wire<AW> *ras[2] = {&ra[0], &ra[1]};
  Wire<DW> *rds[2] = {&rd[0], &rd[1]};
  const Wire<1> *wvs[2] = {&wv[0], &wv[1]};
  const Wire<AW> *was[2] = {&wa[0], &wa[1]};
  const Wire<DW> *wds[2] = {&wd[0], &wd[1]};
  const Wire<SW> *sts[2] = {&st[0], &st[1]};
  explicit AsyncBench(bool chase) {
    if constexpr (AW == DW) {
      if (chase) {
        ras[1] = &rd[0];
        wds[0] = &rd[0];
        was[1] = &rd[1];
      }
    }
  }
};

template <unsigned AW, unsigned DW, std::size_t Depth>
static void stepMatchesTwoPhase(bool chase) {
  using B = AsyncBench<AW, DW, Depth>;
  B a(chase), b(chase);
  typename B::M ma(a.clk, a.rens, a.ras, a.rds, a.wvs, a.was, a.wds, a.sts);
  typename B::M mb(b.clk, b.rens, b.ras, b.rds, b.wvs, b.was, b.wds, b.sts);
  ma.mem_watch(2, 9);
  mb.mem_watch(2, 9);
  std::uint64_t s = 0x9E3779B97F4A7C15ull;
  auto next = [&] {
    s ^= s << 13;
    s ^= s >> 7;
    s ^= s << 17;
    return s;
  };
  for (unsigned cycle = 0; cycle < 4000; ++cycle) {
    for (unsigned p = 0; p < 2; ++p) {
      const std::uint64_t r = next(), d = next();
      for (B *x : {&a, &b}) {
        x->ren[p] = Wire<1>((r >> 0) & 1u);
        x->wv[p] = Wire<1>((r >> 1) & 1u);
        x->ra[p] = Wire<AW>(r >> 8);
        x->wa[p] = Wire<AW>(r >> 24);
        x->wd[p] = Wire<DW>(d);
        x->st[p] = Wire<B::SW>(r >> 40);
      }
    }
    ma.eval();
    mb.eval();
    ma.tick_sample();
    const auto ca = ma.has_pending() ? ma.tick_commit() : 0;
    const auto cb = mb.step();
    assert(ca == cb);
    assert(a.rd[0] == b.rd[0] && a.rd[1] == b.rd[1]);
    assert(ma.mem_hash() == mb.mem_hash());
    const auto &ea = ma.mem_watch_events();
    const auto &eb = mb.mem_watch_events();
    assert(ea.size() == eb.size());
    if (!ea.empty()) {
      assert(ea.back().kind == eb.back().kind && ea.back().port == eb.back().port);
      assert(ea.back().addr == eb.back().addr && ea.back().data == eb.back().data);
      assert(ea.back().strb == eb.back().strb);
    }
    ma.mem_watch_clear();
    mb.mem_watch_clear();
  }
}

int main() {
  // 2 reads x 3 writes, 32 bytes x 32b.
  Wire<1> clk{0};
  Wire<1> rv0{1}, rv1{1};
  Wire<5> ra0{0}, ra1{0};
  Wire<1> wv0{0}, wv1{0}, wv2{0};
  Wire<5> wa0{0}, wa1{0}, wa2{0};
  Wire<32> wd0{0}, wd1{0}, wd2{0};
  Wire<4> ws0{0}, ws1{0}, ws2{0};

  const Wire<1> *rens[] = {&rv0, &rv1};
  const Wire<5> *raddrs[] = {&ra0, &ra1};
  Wire<32> rd0{0}, rd1{0};
  Wire<32> *rds[] = {&rd0, &rd1};
  const Wire<1> *wvs[] = {&wv0, &wv1, &wv2};
  const Wire<5> *was[] = {&wa0, &wa1, &wa2};
  const Wire<32> *wds[] = {&wd0, &wd1, &wd2};
  const Wire<4> *wss[] = {&ws0, &ws1, &ws2};

  static const std::uint8_t init[32] = {
      0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88,
  };
  using M = pycAsyncMemNM<5, 32, 32, 2, 3>;
  M m(clk, rens, raddrs, rds, wvs, was, wds, wss, init);

  // Time-0 init is visible.
  ra0 = Wire<5>{0};
  ra1 = Wire<5>{4};
  m.eval();
  assert(rd0.value() == 0x44332211u);
  assert(rd1.value() == 0x88776655u);

  // Higher write index wins a same-address conflict; reads see pre-write data
  // until the edge commits.
  wv0 = Wire<1>{1};
  wa0 = Wire<5>{8};
  wd0 = Wire<32>{0xAAAAAAAAu};
  ws0 = Wire<4>{0xFu};
  wv1 = Wire<1>{1};
  wa1 = Wire<5>{8};
  wd1 = Wire<32>{0xBBBBBBBBu};
  ws1 = Wire<4>{0xFu};
  wv2 = Wire<1>{0};
  ra0 = Wire<5>{8};
  ra1 = Wire<5>{8};
  m.eval();
  assert(rd0.value() == 0u); // pre-write
  
  m.tick_sample();
  m.tick_commit();
  m.eval();
  assert(rd0.value() == 0xBBBBBBBBu);
  assert(rd1.value() == 0xBBBBBBBBu);

  // Partial strobe on write port 2 only touches byte 1 at address 12.
  wv0 = Wire<1>{0};
  wv1 = Wire<1>{0};
  wv2 = Wire<1>{1};
  wa2 = Wire<5>{12};
  wd2 = Wire<32>{0x11223344u};
  ws2 = Wire<4>{0b0010u};
  ra0 = Wire<5>{12};
  ra1 = Wire<5>{12};
  m.eval();
  assert(rd0.value() == 0u);
  
  m.tick_sample();
  m.tick_commit();
  m.eval();
  assert(rd0.value() == 0x00003300u);

  // ren gates a combinational read to 0.
  wv2 = Wire<1>{0};
  rv0 = Wire<1>{0};
  ra0 = Wire<5>{0};
  m.eval();
  assert(rd0.value() == 0u);
  rv0 = Wire<1>{1};
  m.eval();
  assert(rd0.value() == 0x44332211u);

  // Out-of-range read is 0.
  ra0 = Wire<5>{31};
  m.eval();
  assert(rd0.value() == 0u);

  // A write is sampled once per rising edge: a counter kept in memory
  // advances by one per cycle under two-phase clocking.
  Wire<1> cclk{0}, cr{1}, cwv{1};
  Wire<5> caddr{0};
  Wire<32> crd{0}, cwd{0};
  Wire<4> cst{0xF};
  const Wire<1> *crens[] = {&cr};
  const Wire<5> *craddrs[] = {&caddr};
  Wire<32> *crdatas[] = {&crd};
  const Wire<1> *cwvs[] = {&cwv};
  const Wire<5> *cwaddrs[] = {&caddr};
  const Wire<32> *cwdatas[] = {&cwd};
  const Wire<4> *cwstrbs[] = {&cst};
  pycAsyncMemNM<5, 32, 32, 1, 1> cnt(cclk, crens, craddrs, crdatas, cwvs, cwaddrs, cwdatas, cwstrbs);
  auto settle = [&] {
    cnt.eval();
    cwd = Wire<32>{crd.value() + 1};
  };
  for (unsigned i = 0; i < 16; ++i) {
    settle();
    
    cnt.tick_sample();
    cnt.tick_commit();
    settle();
  }
  settle();
  assert(crd.value() == 16);

  stepMatchesTwoPhase<4, 24, 14>(false);
  stepMatchesTwoPhase<8, 8, 200>(true);

  puts("ASYNC_MEM_NM_TEST_OK");
  return 0;
}
