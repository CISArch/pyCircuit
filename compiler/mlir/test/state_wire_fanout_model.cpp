#include MODEL_HEADER

#include <cassert>
#include <cstdint>
#include <iostream>

int main() {
  pyc::gen::state_wire_fanout model;
  std::uint64_t checksum = 0x9e3779b97f4a7c15ULL;
  std::uint8_t qa = 0, qb = 0, qc = 0, qd = 0, qe = 0;
  // Depth-3 delay lines as the runtime defines them: Q is the oldest of
  // three stages, so Q(c) = next(c - 3) when every edge is enabled. Reset
  // loads the init value into every stage. Stage 0 is the newest.
  std::uint8_t da[3] = {1, 1, 1}, db[3] = {2, 2, 2}, dc[3] = {3, 3, 3};
  constexpr unsigned kCycles = 257;
  for (unsigned cycle = 0; cycle < kCycles; ++cycle) {
    // Reset pulses once mid-run so the per-lane init path is exercised on
    // every lane of the merged loops, not only at time zero.
    const bool reset = cycle < 2 || cycle == 113;
    // The two controls are deliberately out of phase: a loop that read the
    // wrong control, or one control for both groups, diverges within a few
    // cycles.
    const bool en = cycle % 9 != 4 && cycle % 9 != 5;
    const bool other = (cycle % 5) != 2;
    const bool in = (cycle % 3) == 1;
    // gate = (en & in) | ((2*qe) & 1); the second term is always 0.
    const bool gate = en && in;
    const std::uint8_t din = static_cast<std::uint8_t>(cycle * 37 + 11);
    model.rst = pyc::cpp::Wire<1>(reset ? 1 : 0);
    model.en = pyc::cpp::Wire<1>(en ? 1 : 0);
    model.other = pyc::cpp::Wire<1>(other ? 1 : 0);
    model.in = pyc::cpp::Wire<1>(in ? 1 : 0);
    model.din = pyc::cpp::Wire<8>(din);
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

    // Next values, all computed from pre-edge state. The delay lines take
    // the registers' pre-edge Q, so capture them before updating.
    const std::uint8_t oqa = qa, oqb = qb, oqc = qc;
    const std::uint8_t nqa = static_cast<std::uint8_t>(qe + 1);
    const std::uint8_t nqb = static_cast<std::uint8_t>(qa + 2);
    const std::uint8_t nqc = static_cast<std::uint8_t>(qb ^ 3);
    const std::uint8_t nqd = static_cast<std::uint8_t>(qc + 1);
    std::uint8_t nda[3], ndb[3], ndc[3];
    for (unsigned s = 0; s < 3; ++s) {
      nda[s] = da[s];
      ndb[s] = db[s];
      ndc[s] = dc[s];
    }
    if (reset) {
      qa = 1;
      qb = 2;
      qc = 3;
      qd = 0;
      qe = 0;
      for (unsigned s = 0; s < 3; ++s) {
        nda[s] = 1;
        ndb[s] = 2;
        ndc[s] = 3;
      }
    } else {
      if (gate) {
        qa = nqa;
        qb = nqb;
        qc = nqc;
        qd = nqd;
        nda[0] = oqa;
        ndb[0] = oqb;
        ndc[0] = oqc;
        for (unsigned s = 2; s > 0; --s) {
          nda[s] = da[s - 1];
          ndb[s] = db[s - 1];
          ndc[s] = dc[s - 1];
        }
      }
      if (other)
        qe = din;
    }
    for (unsigned s = 0; s < 3; ++s) {
      da[s] = nda[s];
      db[s] = ndb[s];
      dc[s] = ndc[s];
    }
    assert(model.gate.value() == (gate ? 1 : 0));
    assert(model.qa.value() == qa);
    assert(model.qb.value() == qb);
    assert(model.qc.value() == qc);
    assert(model.qd.value() == qd);
    assert(model.qe.value() == qe);
    assert(model.da.value() == da[2]);
    assert(model.db.value() == db[2]);
    assert(model.dc.value() == dc[2]);
    checksum ^= model.qa.value() + 0x9e3779b97f4a7c15ULL +
                (checksum << 6) + (checksum >> 2);
    checksum ^= model.qb.value() + 0x517cc1b727220a95ULL +
                (checksum << 6) + (checksum >> 2);
    checksum ^= model.qc.value() + 0x2545f4914f6cdd1dULL +
                (checksum << 6) + (checksum >> 2);
    checksum ^= model.qd.value() + 0x9e3779b97f4a7c15ULL +
                (checksum << 6) + (checksum >> 2);
    checksum ^= model.qe.value() + 0x517cc1b727220a95ULL +
                (checksum << 6) + (checksum >> 2);
    checksum ^= model.da.value() + 0x2545f4914f6cdd1dULL +
                (checksum << 6) + (checksum >> 2);
    checksum ^= model.db.value() + 0x9e3779b97f4a7c15ULL +
                (checksum << 6) + (checksum >> 2);
    checksum ^= model.dc.value() + 0x517cc1b727220a95ULL +
                (checksum << 6) + (checksum >> 2);
  }
  std::cout << "cycles=" << kCycles << " checksum=" << checksum << "\n";
  return 0;
}
