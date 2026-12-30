#include "pyc_sync_mem.hpp"
#include <cstdio>
template <unsigned AW, unsigned DW, std::size_t Depth, bool OldData>
struct SyncBench {
  using M = pyc::cpp::pycSyncMemNM<AW, DW, Depth, 2, 2, OldData>;
  static constexpr unsigned SW = M::StrbWidth;
  pyc::cpp::Wire<1> clk{0}, ren[2], wv[2];
  pyc::cpp::Wire<AW> ra[2], wa[2];
  pyc::cpp::Wire<DW> rd[2], wd[2];
  pyc::cpp::Wire<SW> st[2];
  const pyc::cpp::Wire<1> *rens[2] = {&ren[0], &ren[1]};
  const pyc::cpp::Wire<AW> *ras[2] = {&ra[0], &ra[1]};
  pyc::cpp::Wire<DW> *rds[2] = {&rd[0], &rd[1]};
  const pyc::cpp::Wire<1> *wvs[2] = {&wv[0], &wv[1]};
  const pyc::cpp::Wire<AW> *was[2] = {&wa[0], &wa[1]};
  const pyc::cpp::Wire<DW> *wds[2] = {&wd[0], &wd[1]};
  const pyc::cpp::Wire<SW> *sts[2] = {&st[0], &st[1]};
  explicit SyncBench(bool chase) {
    if constexpr (AW == DW) {
      if (chase) {
        ras[0] = &rd[1];
        ras[1] = &rd[0];
        wds[0] = &rd[0];
        was[1] = &rd[1];
      }
    }
  }
};

template <unsigned AW, unsigned DW, std::size_t Depth, bool OldData>
static bool stepMatchesTwoPhase(bool chase) {
  using B = SyncBench<AW, DW, Depth, OldData>;
  B a(chase), b(chase);
  typename B::M ma(a.clk, a.rens, a.ras, a.rds, a.wvs, a.was, a.wds, a.sts);
  typename B::M mb(b.clk, b.rens, b.ras, b.rds, b.wvs, b.was, b.wds, b.sts);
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
        x->ren[p] = pyc::cpp::Wire<1>((r >> 0) & 1u);
        x->wv[p] = pyc::cpp::Wire<1>((r >> 1) & 1u);
        x->ra[p] = pyc::cpp::Wire<AW>(r >> 8);
        x->wa[p] = pyc::cpp::Wire<AW>(r >> 24);
        x->wd[p] = pyc::cpp::Wire<DW>(d);
        x->st[p] = pyc::cpp::Wire<B::SW>(r >> 40);
      }
    }
    ma.tick_sample();
    const auto ca = ma.has_pending() ? ma.tick_commit() : 0;
    const auto cb = mb.step();
    if (ca != cb || a.rd[0] != b.rd[0] || a.rd[1] != b.rd[1] || ma.mem_hash() != mb.mem_hash()) {
      printf("FAIL step AW=%u DW=%u old=%d chase=%d cycle %u\n", AW, DW, OldData, chase, cycle);
      return false;
    }
  }
  return true;
}

int main() {
  using pyc::cpp::Wire;
  // 2R3W, 32 entries × 64b
  Wire<1> clk{0}, ren0{1}, ren1{1};
  Wire<5> ra0{0}, ra1{0}, wa0{0}, wa1{0}, wa2{0};
  Wire<1> wv0{0}, wv1{0}, wv2{0};
  Wire<64> rd0{0}, rd1{0}, wd0{0}, wd1{0}, wd2{0};
  Wire<8> st0{0}, st1{0}, st2{0};
  using M = pyc::cpp::pycSyncMemNM<5, 64, 32, 2, 3>;
  const pyc::cpp::Wire<1> *rens[] = {&ren0, &ren1};
  const pyc::cpp::Wire<5> *raddrs[] = {&ra0, &ra1};
  pyc::cpp::Wire<64> *rdatas[] = {&rd0, &rd1};
  const pyc::cpp::Wire<1> *wvs[] = {&wv0, &wv1, &wv2};
  const pyc::cpp::Wire<5> *was[] = {&wa0, &wa1, &wa2};
  const pyc::cpp::Wire<64> *wds[] = {&wd0, &wd1, &wd2};
  const pyc::cpp::Wire<8> *sts[] = {&st0, &st1, &st2};
  M m(clk, rens, raddrs, rdatas, wvs, was, wds, sts);
  // 沿1：三写同址 addr7，port0=AA port1=BB port2=CC → port2 胜；双读口同沿转发
  wv0=Wire<1>{1}; wa0=Wire<5>{7}; wd0=Wire<64>{0xAA}; st0=Wire<8>{0xFF};
  wv1=Wire<1>{1}; wa1=Wire<5>{7}; wd1=Wire<64>{0xBB}; st1=Wire<8>{0xFF};
  wv2=Wire<1>{1}; wa2=Wire<5>{7}; wd2=Wire<64>{0xCC}; st2=Wire<8>{0xFF};
  ra0=Wire<5>{7}; ra1=Wire<5>{7};
  m.tick_sample();
  auto c = m.tick_commit();
  if (rd0.value()!=0xCC || rd1.value()!=0xCC) { printf("FAIL fwd3: %lx %lx\n",(unsigned long)rd0.value(),(unsigned long)rd1.value()); return 1; }
  if (!(c & 3)) { puts("FAIL change bits"); return 1; }
  // 沿2：port0 全字写 addr9=0xDD..DD，port1 strb 只开 byte1 写 0x11 → 0xDD..D11D（byte1 被 port1 覆盖）
  wv0=Wire<1>{1}; wa0=Wire<5>{9}; wd0=Wire<64>{0xDDDDDDDDDDDDDDDDull}; st0=Wire<8>{0xFF};
  wv1=Wire<1>{1}; wa1=Wire<5>{9}; wd1=Wire<64>{0x1111111111111111ull}; st1=Wire<8>{0x02};
  wv2=Wire<1>{0};
  ra0=Wire<5>{9}; ra1=Wire<5>{9};
  m.tick_sample(); m.tick_commit();
  if (rd0.value()!=0xDDDDDDDDDDDD11DDull) { printf("FAIL strb: %lx\n",(unsigned long)rd0.value()); return 1; }
  // 沿3：双读口读不同地址
  wv0=Wire<1>{0}; wv1=Wire<1>{0};
  ra0=Wire<5>{7}; ra1=Wire<5>{9};
  m.tick_sample(); m.tick_commit();
  if (rd0.value()!=0xCC || rd1.value()!=0xDDDDDDDDDDDD11DDull) { printf("FAIL rd2: %lx %lx\n",(unsigned long)rd0.value(),(unsigned long)rd1.value()); return 1; }
  // read_mode=old: read-during-write must return the PRE-write data.
  using O = pyc::cpp::pycSyncMemNM<5, 64, 32, 1, 1, true>;
  Wire<1> oren{1}, owv{0}; Wire<5> ora{0}, owa{0};
  Wire<64> ord{0}, owd{0}; Wire<8> ost{0};
  const pyc::cpp::Wire<1> *orens[] = {&oren};
  const pyc::cpp::Wire<5> *oraddrs[] = {&ora};
  pyc::cpp::Wire<64> *ordatas[] = {&ord};
  const pyc::cpp::Wire<1> *owvs[] = {&owv};
  const pyc::cpp::Wire<5> *owaddrs[] = {&owa};
  const pyc::cpp::Wire<64> *owdatas[] = {&owd};
  const pyc::cpp::Wire<8> *owstrbs[] = {&ost};
  O om(clk, orens, oraddrs, ordatas, owvs, owaddrs, owdatas, owstrbs);
  owv=Wire<1>{1}; owa=Wire<5>{3}; owd=Wire<64>{0x55}; ost=Wire<8>{0xFF}; ora=Wire<5>{3};
  om.tick_sample(); om.tick_commit();
  if (ord.value()!=0) { printf("FAIL old-rdw: read %lx, want pre-write 0\n",(unsigned long)ord.value()); return 1; }
  ora=Wire<5>{3};
  om.tick_sample(); om.tick_commit();
  if (ord.value()!=0x55) { printf("FAIL old-next: read %lx, want 0x55\n",(unsigned long)ord.value()); return 1; }
  // Optional static init is visible before the first edge.
  static const std::uint64_t initWords[8] = {0x11223344ull, 0, 0, 0, 0, 0, 0, 0x55667788ull};
  using I = pyc::cpp::pycSyncMemNM<3, 32, 8, 1, 1>;
  Wire<1> iclk{0}, irv{0}, iwv{0};
  Wire<3> ira{0}, iwa{0};
  Wire<32> ird{0}, iwd{0};
  Wire<4> ist{0};
  const pyc::cpp::Wire<1> *irens[] = {&irv};
  const pyc::cpp::Wire<3> *iraddrs[] = {&ira};
  pyc::cpp::Wire<32> *irdatas[] = {&ird};
  const pyc::cpp::Wire<1> *iwvs[] = {&iwv};
  const pyc::cpp::Wire<3> *iwaddrs[] = {&iwa};
  const pyc::cpp::Wire<32> *iwdatas[] = {&iwd};
  const pyc::cpp::Wire<4> *iwstrbs[] = {&ist};
  I im(iclk, irens, iraddrs, irdatas, iwvs, iwaddrs, iwdatas, iwstrbs, initWords);
  if (im.peekEntry(0) != 0x11223344ull || im.peekEntry(7) != 0x55667788ull) {
    puts("FAIL init");
    return 1;
  }
  // A write is sampled once per rising edge: a counter kept in memory
  // advances by one per cycle under two-phase clocking.
  Wire<1> cclk{0}, cr{1}, cwv{1};
  Wire<5> caddr{0};
  Wire<64> crd{0}, cwd{0};
  Wire<8> cst{0xFF};
  const pyc::cpp::Wire<1> *crens[] = {&cr};
  const pyc::cpp::Wire<5> *craddrs[] = {&caddr};
  pyc::cpp::Wire<64> *crdatas[] = {&crd};
  const pyc::cpp::Wire<1> *cwvs[] = {&cwv};
  const pyc::cpp::Wire<5> *cwaddrs[] = {&caddr};
  const pyc::cpp::Wire<64> *cwdatas[] = {&cwd};
  const pyc::cpp::Wire<8> *cwstrbs[] = {&cst};
  pyc::cpp::pycSyncMemNM<5, 64, 32, 1, 1> cm(cclk, crens, craddrs, crdatas, cwvs, cwaddrs, cwdatas, cwstrbs);
  for (unsigned i = 0; i < 16; ++i) {
    cwd = Wire<64>{crd.value() + 1};
    cm.tick_sample(); cm.tick_commit();
    cwd = Wire<64>{crd.value() + 1};
  }
  if (crd.value() != 16) { printf("FAIL posedge counter: %lx\n",(unsigned long)crd.value()); return 1; }

  if (!stepMatchesTwoPhase<3, 20, 6, false>(false) || !stepMatchesTwoPhase<3, 20, 6, true>(false) ||
      !stepMatchesTwoPhase<4, 4, 12, false>(true) || !stepMatchesTwoPhase<4, 4, 12, true>(true))
    return 1;

  puts("SYNC_MEM_NM_TEST_OK");
  return 0;
}
